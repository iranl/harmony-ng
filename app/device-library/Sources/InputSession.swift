import Combine
import CoreFoundation
import Foundation

// The only write this session can construct is the selected handset's map.
struct InputPage: Decodable {
  struct Key: Decodable, Identifiable {
    let id, name, summary: String
    let x, y: CGFloat
    let bound: Bool
  }
  struct Item: Decodable, Identifiable { let id, name: String }
  struct Command: Decodable {
    let id, name, device: String
    let index: Int
    let enabled, matter, visible: Bool
    let hard: String?
  }
  let buttons: [Key]
  let commands: [Command]
  let activities, screens: [Item]
  let name, map, `guard`: String
  let changes: [String]
  let image: Data?
  let dirty, legacy: Bool
  let width, height: CGFloat
}

@MainActor final class InputSession: ObservableObject {
  typealias Row = [String: Any]
  @Published var page: InputPage?
  @Published var problem: String?
  @Published var busy = false
  @Published var blocked = false
  @Published var saved = false
  @Published var scope = ""
  @Published var selected = "play"
  private(set) var photo: Data?
  private var snapshot = Row()
  private var ops = [Row]()
  private let request: LibraryRequest
  private let slot: Int
  private func route(_ save: Bool) -> String {
    let suffix = save ? "-save" : ""
    return slot == 0 ? "remote-mapping" + suffix : "rf-mapping" + suffix + "?slot=\(slot)"
  }

  init(slot: Int, request: @escaping LibraryRequest) {
    self.slot = slot
    self.request = request
  }
  func read(_ path: String, body: Data? = nil) async throws -> Row {
    guard let result = try JSONSerialization.jsonObject(with: await request(path, body)) as? Row
    else { throw LibraryError("Unexpected Hub response.") }
    if let error = result["error"] as? String, !error.isEmpty { throw LibraryError(error) }
    return result
  }
  private func fetch() async throws -> Row {
    guard (0...6).contains(slot) else { throw LibraryError("Unknown remote.") }
    let status = try await read("status")
    guard status["role"] as? String == "admin" else {
      throw LibraryError("Administrator required.")
    }
    let remote = try await read(slot == 0 ? "bt-status" : "rf/status")
    let plugins = try await read("plugins")
    let activities = try await read("activities")
    let inventory = try await read("inventory")
    guard let acts = activities["activities"] as? [Row],
      let devices = inventory["devices"] as? [Row]
    else { throw LibraryError("Check the Hub inventory and reopen this remote.") }
    return [
      "slot": slot, "status": status, "remote": remote, "plugins": plugins, "activities": acts,
      "devices": devices, "map": try await read(route(false)),
    ]
  }
  private func evaluate(_ data: Row, _ edits: [Row], _ context: String, image: Bool = false)
    async throws -> InputPage
  {
    let body = try JSONSerialization.data(
      withJSONObject: ["snapshot": data, "scope": context, "ops": edits, "image": image] as Row)
    let result = try await request("input-preview", body)
    if let err = try JSONSerialization.jsonObject(with: result) as? Row,
      let reason = err["error"] as? String
    {
      throw LibraryError(reason)
    }
    return try JSONDecoder().decode(InputPage.self, from: result)
  }

  func load() async {
    guard !busy, page == nil else { return }
    busy = true
    defer { busy = false }
    do {
      snapshot = try await fetch()
      let result = try await evaluate(snapshot, [], "", image: true)
      photo = result.image
      if !result.buttons.contains(where: { $0.id == selected }) {
        selected = result.buttons.first?.id ?? ""
      }
      page = result
      problem = nil
    } catch { problem = error.localizedDescription }
  }

  func change(_ action: String = "", id: String = "", index: Int = 0, context: String? = nil) async
  {
    guard !busy, !blocked, !saved, page != nil else { return }
    busy = true
    defer { busy = false }
    var next = ops
    if action == "undo" {
      _ = next.popLast()
    } else if !action.isEmpty {
      next.append(["action": action, "scope": scope, "key": selected, "id": id, "index": index])
    }
    do {
      let nextScope = context ?? scope
      page = try await evaluate(snapshot, next, nextScope)
      scope = nextScope
      ops = next
      problem = nil
    } catch { problem = error.localizedDescription }
  }

  func save() async {
    guard let page, page.dirty, !blocked, !busy, !saved else { return }
    busy = true
    defer { busy = false }
    var sent = false
    do {
      let fresh = try await fetch()
      let checked = try await evaluate(fresh, [], "")
      guard page.guard == checked.guard else {
        throw LibraryError(
          "The Hub, handset, plugins, inventory or map changed. Reopen before editing.")
      }
      let data = Data(page.map.utf8)
      let expected = try JSONSerialization.data(
        withJSONObject: JSONSerialization.jsonObject(with: data), options: .sortedKeys)
      // The Hub can change while the inventory and map are being loaded.
      // Recheck at the write boundary, then again after the read-back.
      guard let unit = (snapshot["status"] as? Row)?["hub_id"] as? String else {
        throw LibraryError("Reopen the editor to verify the Hub.")
      }
      let current = try await read("status")
      guard current["hub_id"] as? String == unit, current["role"] as? String == "admin" else {
        throw LibraryError("Hub or administrator access changed. Nothing was saved.")
      }
      try Task.checkCancellation()
      sent = true
      let ack = try await read(route(true), body: data)
      guard let ok = ack["ok"] as? NSNumber, CFGetTypeID(ok) == CFBooleanGetTypeID(), ok.boolValue,
        try await JSONSerialization.data(withJSONObject: read(route(false)), options: .sortedKeys)
          == expected,
        try await read("status")["hub_id"] as? String == unit
      else { throw LibraryError("Read-back failed.") }
      problem = nil
      saved = true
    } catch {
      blocked = true
      problem =
        sent
        ? "Save unconfirmed. Reopen to check the Hub before retrying." : error.localizedDescription
    }
  }
}
