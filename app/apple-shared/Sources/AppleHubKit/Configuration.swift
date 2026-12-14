import Foundation

/// Preserve complete steps, including plugin fields, hold durations and switch markers.
public struct SequenceStep: Hashable, Sendable {
    public let type, deviceID, command: String
    public let delay: Int?
    public let hold: Int
    public let commandID, transport, plugin: String?
    public var canHold: Bool { type == "Command" && !command.hasPrefix("BT:") && !command.hasPrefix("HID:") }
    private let encoded: Data

    init(_ json: Object) throws {
        type = json["type"] as? String ?? "Command"
        deviceID = identifier(json["deviceId"]) ?? ""
        command = json["command"] as? String ?? ""
        delay = identifier(json["delay"]).flatMap(Int.init)
        hold = identifier(json["hold"]).flatMap(Int.init) ?? 0
        commandID = identifier(json["commandId"])
        transport = json["transport"] as? String
        plugin = json["plugin"] as? String
        encoded = try JSONSerialization.data(withJSONObject: json, options: .sortedKeys)
    }
    public init(deviceID: String, command: String) throws {
        try self.init(["type": "Command", "deviceId": deviceID, "command": command])
    }
    public init(deviceID: String, command: DeviceCommand) throws {
        var row: Object = ["type": "Command", "deviceId": deviceID, "command": command.name]
        row["commandId"] = command.id
        row["transport"] = command.transport
        row["plugin"] = command.plugin
        try self.init(row)
    }

    public func timed(delay: Int, hold: Int) throws -> Self {
        guard type != "Switched", (0...120000).contains(delay), (0...10000).contains(hold),
              type != "Delay" || delay > 0, canHold || hold == 0,
              var row = try object() as? Object else { throw HubError.rejected("Invalid step timing.") }
        row["delay"] = delay == 0 ? nil : delay
        row["hold"] = hold == 0 ? nil : hold
        return try Self(row)
    }

    public init(delay: Int) throws {
        guard (1...120000).contains(delay) else { throw HubError.rejected("Invalid delay.") }
        try self.init(["type": "Delay", "delay": delay])
    }
    func object() throws -> Any { try JSONSerialization.jsonObject(with: encoded) }
}

private let stale = HubError.rejected("The configuration changed on the Hub. Discard your draft and refresh before editing again.")

private func checkName(_ name: String) throws {
    guard !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
          name.utf8.count <= 255, name.rangeOfCharacter(from: .controlCharacters) == nil else {
        throw HubError.rejected("Enter a shorter, non-empty name.")
    }
}

public struct ActivitySettings: Hashable, Sendable {
    public var name: String
    public var order: Int
    public var deviceIDs: [String]
    public var start, stop: [SequenceStep]

    public init(order: Int) {
        self.order = order
        name = ""
        deviceIDs = []
        start = []
        stop = []
    }

    init?(_ json: Object) {
        guard let title = json["name"] as? String, let ids = json["deviceIds"] as? [Any],
              let on = json["startSequence"] as? [Object], let off = json["stopSequence"] as? [Object],
              let first = try? on.map(SequenceStep.init), let last = try? off.map(SequenceStep.init) else { return nil }
        name = title
        order = json["order"] as? Int ?? 1
        deviceIDs = ids.compactMap(identifier)
        guard deviceIDs.count == ids.count else { return nil }
        start = first
        stop = last
    }

    public func requiresDevice(_ id: String) -> Bool {
        start.contains { $0.deviceID == id } || stop.contains { $0.deviceID == id }
    }

    // Unlike device-save, activity-save replaces both sequences and the membership list.
    func body(original: Activity?, latest: [Object]) throws -> Object {
        try checkName(name)
        var result: Object = [:]
        if let original {
            let matches = latest.filter { identifier($0["id"]) == original.id }
            guard !original.id.isEmpty, original.id != "-1", matches.count == 1, let row = matches.first,
                  let prior = original.settings, ActivitySettings(row) == prior else { throw stale }
            guard !prior.deviceIDs.contains(where: { !deviceIDs.contains($0) && requiresDevice($0) }) else {
                throw HubError.rejected("Remove the device’s sequence steps first.")
            }
            result = row
            if order != prior.order { result["order"] = order }
        } else {
            guard !deviceIDs.isEmpty else { throw HubError.rejected("Include at least one device.") }
            result["order"] = order
        }
        if order != original?.settings?.order && !(1...99).contains(order) {
            throw HubError.rejected("Choose a display order from 1 to 99.")
        }
        result["name"] = name
        result["deviceIds"] = deviceIDs
        result["startSequence"] = try start.map { try $0.object() }
        result["stopSequence"] = try stop.map { try $0.object() }
        return result
    }
}

public struct DeviceSettings: Hashable, Sendable {
    public var name: String
    public var alwaysOn, hiddenOnRemote, hiddenOnWeb: Bool
    public var emitterMask: Int?
    public var warmup, betweenDevices, betweenKeys, repeatDelay: Int

    init(_ json: Object) {
        name = json["name"] as? String ?? identifier(json["id"]) ?? ""
        alwaysOn = json["isPowerAlwaysOn"] as? Bool ?? false
        hiddenOnRemote = json["hideOnRemote"] as? Bool ?? false
        hiddenOnWeb = json["hideInDevicesTab"] as? Bool ?? false
        if let mask = json["controlPort"] as? Int, (0...7).contains(mask) { emitterMask = mask }
        warmup = json["powerOnDelay"] as? Int ?? 1500
        betweenDevices = json["interDeviceDelay"] as? Int ?? 500
        betweenKeys = json["interKeyDelay"] as? Int ?? 100
        repeatDelay = json["holdInterKeyDelay"] as? Int ?? 200
    }

    func patch(original: Device, latest: [Device]) throws -> Object {
        let matches = latest.filter { $0.id == original.id }
        guard !original.id.isEmpty, matches.count == 1, let current = matches.first,
              current.type == original.type else { throw stale }
        var result: Object = ["deviceId": original.id]
        func add<T: Equatable>(_ key: String, _ path: KeyPath<Self, T>) throws {
            let old = original.settings[keyPath: path]
            guard self[keyPath: path] != old else { return }
            guard current.settings[keyPath: path] == old else { throw stale }
            result[key] = self[keyPath: path]
        }
        if emitterMask != original.settings.emitterMask {
            guard let mask = emitterMask, (1...7).contains(mask), original.settings.emitterMask != nil,
                  current.settings.emitterMask == original.settings.emitterMask else { throw stale }
            result["controlPort"] = mask
        }
        try add("name", \.name)
        try add("hideOnRemote", \.hiddenOnRemote)
        try add("hideInDevicesTab", \.hiddenOnWeb)
        try add("isPowerAlwaysOn", \.alwaysOn)
        try add("powerOnDelay", \.warmup)
        try add("interDeviceDelay", \.betweenDevices)
        try add("interKeyDelay", \.betweenKeys)
        try add("holdInterKeyDelay", \.repeatDelay)
        if result["name"] != nil { try checkName(name) }
        guard (0...120000).contains(warmup),
              [betweenDevices, betweenKeys, repeatDelay].allSatisfy({ (0...10000).contains($0) }) else {
            throw HubError.rejected("Check the device delays.")
        }
        return result
    }
}

extension HubClient {
    public func saveActivity(_ draft: ActivitySettings, original: Activity?) async throws {
        guard let rows = try await request("activities")["activities"] as? [Object] else { throw HubError.invalidResponse }
        let body = try draft.body(original: original, latest: rows)
        _ = try await request("activity-save", body)
    }

    public func saveDevice(_ draft: DeviceSettings, original: Device) async throws {
        let latest = try await devices()
        let body = try draft.patch(original: original, latest: latest)
        if body.count > 1 { _ = try await request("device-save", body) }
    }
}
