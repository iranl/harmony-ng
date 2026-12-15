import Foundation

public typealias LibraryRequest = (_ route: String, _ body: Data?) async throws -> Data
typealias Row = [String: Any]

private func identifier(_ value: Any?) -> String? {
  if let text = value as? String { return text.nonEmpty }
  if let number = value as? Int { return String(number) }
  return nil
}

struct Equipment: Identifiable {
  let id: String
  let name: String
  let brand: String
  let model: String
  let infrared: Bool
  let codes: [String: String]

  init(_ row: Row) throws {
    guard let id = identifier(row["id"]), let name = row["name"] as? String else {
      throw LibraryError("Incomplete device inventory.")
    }
    self.id = id
    self.name = name
    brand = row["manufacturer"] as? String ?? ""
    model = row["model"] as? String ?? ""
    let commands = row["commands"] as? [Any]
    var values = [String: String]()
    for entry in commands ?? [] {
      let command = entry as? Row
      if let key = (entry as? String ?? command?["name"] as? String)?.trimmed {
        values[key.lowercased()] =
          (command?["raw"] as? String ?? command?["keyCode"] as? String ?? "").uppercased()
      }
    }
    codes = values
    let kind = (row["type"] as? String ?? "").lowercased()
    infrared =
      row["controlPort"] != nil && row["plugin"] == nil && row["transports"] == nil
      && !["combined", "bt", "bthid", "mqtt", "tcp", "http", "plugin"].contains(kind)
      && !kind.contains("bluetooth") && commands?.count == values.count
  }

  func sameDevice(_ other: Equipment) -> Bool {
    id == other.id && name == other.name && brand == other.brand && model == other.model
  }
}

struct Scene: Identifiable {
  let id: String
  let name: String
  let members: [String]
  let original: Row

  init(_ row: Row) throws {
    guard let id = identifier(row["id"]), let name = row["name"] as? String,
      let ids = row["deviceIds"] as? [Any], ids.count == ids.compactMap(identifier).count,
      row["startSequence"] is [Row], row["stopSequence"] is [Row]
    else {
      throw LibraryError("The Hub returned incomplete activity settings. Refresh before editing.")
    }
    self.id = id
    self.name = name
    members = ids.compactMap(identifier)
    original = row
  }

  func required(_ device: String) -> Bool {
    identifier(original["numpadDevice"]) == device
      || ["startSequence", "stopSequence"].contains { field in
        (original[field] as? [Row] ?? []).contains { identifier($0["deviceId"]) == device }
      }
  }

  func patch(_ device: String, include: Bool) throws -> Row {
    var copy = original
    var members = self.members
    if include {
      if !members.contains(device) { members.append(device) }
    } else {
      guard !required(device) else {
        throw LibraryError("Remove this device from the sequence or number pad first.")
      }
      members.removeAll { $0 == device }
    }
    copy["deviceIds"] = members
    return copy
  }
}

struct Plan {
  var target: Equipment?
  var name = ""
  var brand = ""
  var model = ""
  var commands = [Signal]()
  var changes = [Scene]()
}

struct LibraryHub {
  let request: LibraryRequest

  private func call(_ route: String, _ body: Row? = nil) async throws -> Row {
    let data = try body.map {
      try JSONSerialization.data(withJSONObject: $0, options: .withoutEscapingSlashes)
    }
    guard (data?.count ?? 0) <= 63 * 1024 else {
      throw LibraryError("The change exceeds the Hub’s request limit.")
    }
    let result = try await request(route, data)
    guard let row = try JSONSerialization.jsonObject(with: result) as? Row,
      row["success"] as? Bool != false, row["ok"] as? Bool != false,
      data == nil || row["ok"] as? Bool == true || row["success"] as? Bool == true
    else {
      throw LibraryError("The Hub did not confirm the change.")
    }
    return row
  }

  func devices() async throws -> [Equipment] {
    guard let rows = try await call("inventory")["devices"] as? [Row] else {
      throw LibraryError("Couldn’t read devices.")
    }
    let items = try rows.map(Equipment.init)
    guard Set(items.map(\.id)).count == items.count else {
      throw LibraryError("Duplicate device IDs on this Hub.")
    }
    return items
  }

  func activities() async throws -> [Scene] {
    guard let rows = try await call("activities")["activities"] as? [Row] else {
      throw LibraryError("Couldn’t read activities.")
    }
    let items = try rows.filter { identifier($0["id"]) != "-1" }.map(Scene.init)
    guard Set(items.map(\.id)).count == items.count else {
      throw LibraryError("Duplicate activity IDs on this Hub.")
    }
    return items
  }

  private func check(_ scenes: [Scene]) async throws {
    guard !scenes.isEmpty else { return }
    let current = try await activities()
    for scene in scenes {
      guard let found = current.first(where: { $0.id == scene.id }),
        NSDictionary(dictionary: found.original).isEqual(to: scene.original)
      else {
        throw LibraryError("“\(scene.name)” changed. Reopen the library to review it.")
      }
    }
  }

  // The first write creates the device WITH its first group of commands. Subsequent
  // writes only append missing names. Reopening after a lost response is safe.
  func apply(_ plan: Plan, progress: @MainActor (String) -> Void) async throws {
    let list = try await devices()
    try await check(plan.changes)
    var target = plan.target
    if let prior = target {
      guard let found = list.first(where: { $0.id == prior.id }), prior.sameDevice(found),
        plan.commands.isEmpty || (found.infrared && found.codes == prior.codes)
      else {
        throw LibraryError("Device changed. Refresh and review its commands.")
      }
    } else {
      guard !plan.commands.isEmpty, plan.name.validLabel,
        [plan.brand, plan.model].allSatisfy({ $0.isEmpty || $0.validLabel })
      else {
        throw LibraryError("Check the device name and command selection.")
      }
      guard
        !list.contains(where: {
          $0.name.trimmed.caseInsensitiveCompare(plan.name.trimmed) == .orderedSame
        })
      else {
        throw LibraryError(
          "That name is already in use. Choose the existing device or give this one a unique name.")
      }
    }
    var pending = plan.commands[...]
    var verified = [Signal]()
    while !pending.isEmpty {
      var batch = [Row]()
      var size = 0
      while let signal = pending.first {
        guard target?.codes[signal.name.lowercased()] == nil else {
          throw LibraryError(
            "A command with this name already exists. Refresh to keep the saved version.")
        }
        let entry: Row = ["name": signal.name, "raw": signal.raw]
        size += try JSONSerialization.data(withJSONObject: entry).count + 1
        if size > 60 * 1024 { break }
        batch.append(entry)
        verified.append(pending.removeFirst())
      }
      guard !batch.isEmpty else { throw LibraryError("A command exceeds the Hub’s request limit.") }
      await progress("Saving commands · \(verified.count) of \(plan.commands.count)")
      let id: String
      if let existing = target {
        id = existing.id
        let result = try await call("commands-batch", ["deviceId": id, "commands": batch])
        guard result["count"] as? Int == batch.count else {
          throw LibraryError("Incomplete command batch.")
        }
      } else {
        let result = try await call(
          "device-save",
          [
            "name": plan.name.trimmed, "type": "Generic",
            "manufacturer": plan.brand, "model": plan.model, "controlPort": 7, "commands": batch,
          ])
        guard let created = identifier(result["deviceId"] ?? result["id"]),
          !list.contains(where: { $0.id == created })
        else { throw LibraryError("Couldn’t verify the new device ID.") }
        id = created
      }
      guard let saved = try await devices().first(where: { $0.id == id }),
        target?.sameDevice(saved) ?? (saved.name == plan.name.trimmed),
        saved.infrared, verified.allSatisfy({ saved.codes[$0.name.lowercased()] == $0.raw })
      else {
        throw LibraryError(
          "The Hub didn’t return the expected IR commands. Check Devices before retrying.")
      }
      target = saved
    }
    guard let target else { throw LibraryError("No device selected.") }
    for scene in plan.changes {
      await progress("Updating \(scene.name)")
      guard let current = try await devices().first(where: { $0.id == target.id }),
        target.sameDevice(current)
      else { throw LibraryError("The target device changed.") }
      try await check([scene])
      let include = !scene.members.contains(target.id)
      let body = try scene.patch(target.id, include: include)
      _ = try await call("activity-save", body)
      guard let saved = try await activities().first(where: { $0.id == scene.id }),
        saved.members == body["deviceIds"] as? [String],
        ["startSequence", "stopSequence"].allSatisfy({ key in
          (saved.original[key] as? NSArray)?.isEqual(body[key]) == true
        })
      else {
        throw LibraryError("Couldn’t verify \(scene.name).")
      }
    }
  }
}
