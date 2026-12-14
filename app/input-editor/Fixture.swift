// Standalone mapper harness. No discovery, network, Keychain or control transport.
import HNGInput
import SwiftUI

@MainActor final class Fixture {
  typealias Row = [String: Any]
  var values: Row
  var writes = 0
  var interruption = ""
  var lost = false
  var mismatch = false
  init(_ url: URL) throws {
    values = try JSONSerialization.jsonObject(with: Data(contentsOf: url)) as! Row
  }
  func request(_ path: String, _ body: Data?) async throws -> Data {
    if path == "input-preview", let body {
      guard let answer = String(decoding: body, as: UTF8.self).withCString(hng_render_map) else {
        throw CancellationError()
      }
      defer { free(answer) }
      return Data(bytes: answer, count: strlen(answer))
    }
    let key =
      [
        "bt-status": "remote", "rf/status": "remote", "remote-mapping": "map",
        "rf-mapping?slot=2": "map",
      ][path] ?? path
    if path == "remote-mapping" {
      if interruption == "lateSwitch" || (interruption == "afterWrite" && writes > 0) {
        values["status"] = ["role": "admin", "hub_id": "different", "hub_name": "Studio"]
      } else if interruption == "roleLoss" {
        var status = values["status"] as! Row
        status["role"] = "user"
        values["status"] = status
      }
    }
    let value: Any
    switch key {
    case "activities": value = ["activities": values["activities"]!]
    case "inventory": value = ["devices": values["devices"]!]
    case "remote-mapping-save", "rf-mapping-save?slot=2":
      writes += 1
      if lost { throw CancellationError() }
      if !mismatch { values["map"] = try JSONSerialization.jsonObject(with: body!) }
      if interruption == "numericAck" { value = ["ok": 1] } else { value = ["ok": true] }
    case "status", "remote", "plugins", "map": value = values[key]!
    default: fatalError("Unexpected operation " + path)
    }
    return try JSONSerialization.data(withJSONObject: value)
  }
}
#if os(macOS)
  @main struct MapperChecks {
    @MainActor static func main() async throws {
      let url = URL(fileURLWithPath: CommandLine.arguments[1])
      for mode in [
        "lateSwitch", "roleLoss", "afterWrite", "numericAck", "ok", "lost", "mismatch", "devices",
        "activities", "map", "status", "remote", "plugins",
      ] {
        let f = try Fixture(url)
        let s = InputSession(slot: 0, request: f.request)
        await s.load()
        precondition(s.page?.buttons.count == 51, s.problem ?? "Missing keys")
        if mode == "ok" {
          let root = url.deletingLastPathComponent().deletingLastPathComponent()
          let metadata = root.deletingLastPathComponent().appendingPathComponent(
            "plugins/ps3-bd-remote/artwork.json")
          let artwork =
            try JSONSerialization.jsonObject(with: Data(contentsOf: metadata)) as! Fixture.Row
          let points = artwork["hotspots"] as! [String: [Int]]
          let buttons = s.page!.buttons
          precondition(s.page!.width == 170 && s.page!.height == 690)
          precondition(Set(buttons.map(\.id)) == Set(points.keys))
          for button in buttons {
            precondition(points[button.id] == [Int(button.x), Int(button.y)])
          }
          let image = try Data(
            contentsOf: root.appendingPathComponent("gpui-ios/assets/products/ps3-bd.png"))
          precondition(s.photo == image)
          print("Passed registered artwork and all 51 coordinates through Swift")
        }
        s.selected = "red"
        await s.change(context: "a:1")
        await s.change("bind", id: "smart", index: 3)
        precondition(s.page?.dirty == true && f.writes == 0, s.problem ?? "Missing change")
        f.interruption = mode
        switch mode {
        case "lost": f.lost = true
        case "mismatch": f.mismatch = true
        case "devices", "activities": f.values[mode] = []
        case "map": f.values[mode] = ["activities": ["-1": ["play": ["action": "activity_stop"]]]]
        case "status":
          f.values[mode] = ["role": "admin", "hub_id": "another", "hub_name": "Studio"]
        case "remote":
          f.values[mode] =
            ["running": true, "bd_remote": ["scoped_mapping": true, "addr": "02:00:00:00:00:02"]]
            as Fixture.Row
        case "plugins": f.values[mode] = ["plugins": []]
        default: break
        }
        await s.save()
        await s.save()
        precondition(
          f.writes
            == (["ok", "lost", "mismatch", "afterWrite", "numericAck"].contains(mode) ? 1 : 0))
        precondition(s.saved == (mode == "ok") && s.blocked == (mode != "ok"), s.problem ?? mode)
        if mode == "ok" {
          let reopened = InputSession(slot: 0, request: f.request)
          await reopened.load()
          await reopened.change(context: "a:1")
          reopened.selected = "red"
          precondition(
            reopened.page?.buttons.first(where: { $0.id == "red" })?.summary.contains(
              "Movie lights") == true)
          await reopened.change("clear")
          await reopened.save()
          precondition(reopened.saved && f.writes == 2)
        }
        print("Passed", mode)
      }
      let rf = try Fixture(url)
      // Menu and Home have implicit hardware bindings, so use actual screen-only commands.
      rf.values["devices"] = [
        [
          "id": "tv", "name": "Studio TV",
          "commands": [
            "Menu", "InputTV", "Netflix", "Audio mode", "Picture settings", "Sleep timer",
          ],
        ] as Fixture.Row
      ]
      rf.values["remote"] =
        [
          "running": true,
          "slots": [
            [
              "slot": 2, "active": true, "model": "elite", "remote_id": "studio-elite",
              "rf_address": "11223344", "has_screen": true,
            ] as Fixture.Row
          ],
        ] as Fixture.Row
      rf.values["map"] =
        [
          "slot": 2,
          "devices": [
            "tv": [
              "screen_buttons": [["label": "Broadcast TV", "deviceId": "tv", "command": "InputTV"]]
            ]
          ],
        ] as Fixture.Row
      let elite = InputSession(slot: 2, request: rf.request)
      await elite.load()
      precondition(elite.page?.screens.isEmpty == false, elite.problem ?? "No screens")
      await elite.change(context: "d:tv")
      elite.selected = "Red"
      await elite.change("bind", id: "tv", index: 1)
      precondition(
        elite.page?.commands.first(where: { $0.name == "InputTV" })?.hard == "Red"
          && rf.writes == 0,
        elite.problem ?? "InputTV on hard key")
      await elite.change("toggle", id: "tv", index: 2)
      precondition(
        elite.problem == nil
          && elite.page?.commands.first(where: { $0.name == "Netflix" })?.visible == true)
      await elite.save()
      precondition(elite.saved && rf.writes == 1, elite.problem ?? "RF write")
      let check = InputSession(slot: 2, request: rf.request)
      await check.load()
      await check.change(context: "d:tv")
      check.selected = "Red"
      await check.change("clear")
      precondition(
        check.page?.commands.first(where: { $0.name == "InputTV" })?.visible == true,
        check.problem ?? "Restore")
      print("Passed Elite screen filtering and restore")
      guard CommandLine.arguments.count > 2 else { return }
      let app = NSApplication.shared
      app.setActivationPolicy(.accessory)
      let fixture = try Fixture(url)
      let s = InputSession(slot: 0, request: fixture.request)
      await s.load()
      s.selected = "red"
      await s.change(context: "a:1")
      await s.change("bind", id: "smart", index: 3)
      if CommandLine.arguments.count > 3 {
        await check.change("undo")
      }
      let root = InputMapper(preview: CommandLine.arguments.count > 3 ? check : s).frame(
        width: 910, height: 730)
      let view = NSHostingView(rootView: root)
      view.frame = NSRect(x: 0, y: 0, width: 910, height: 730)
      let window = NSWindow(
        contentRect: view.frame, styleMask: [.borderless], backing: .buffered, defer: false)
      window.contentView = view
      window.appearance = NSAppearance(named: .darkAqua)
      window.orderBack(nil)
      try await Task.sleep(nanoseconds: 500_000_000)
      view.layoutSubtreeIfNeeded()
      let rep = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
      view.cacheDisplay(in: view.bounds, to: rep)
      try rep.representation(using: .png, properties: [:])!.write(
        to: URL(fileURLWithPath: CommandLine.arguments[2]))
    }
  }
#elseif targetEnvironment(simulator)
  @main struct MapperDemo: App {
    let f = try! Fixture(Bundle.main.url(forResource: "fixture", withExtension: "json")!)
    var body: some SwiftUI.Scene {
      WindowGroup { InputMapper(slot: 0, request: f.request, close: {}) }
    }
  }
#endif
