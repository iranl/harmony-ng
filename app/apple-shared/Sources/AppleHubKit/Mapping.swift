import Foundation

public struct Command: Sendable, Equatable {
    public let deviceID, name: String
    var commandID, transport, plugin: String?
    public init(deviceID: String, name: String) {
        self.deviceID = deviceID
        self.name = name
    }
}

public struct RemoteMapping: Sendable {
    private enum Binding: Sendable {
        case send(Command), start(String), stop, unavailable
    }
    private var pages: [String: [String: Binding]] = [:]
    private var devicePages: [String: [String: Binding]] = [:]
    public init() {}
    init(_ json: Object) {
        pages = Self.parse(json["activities"] as? Object ?? json)
        devicePages = Self.parse(json["devices"] as? Object ?? [:])
    }
    private static func parse(_ entries: Object) -> [String: [String: Binding]] {
        var pages: [String: [String: Binding]] = [:]
        for (page, entry) in entries {
            guard let keys = entry as? Object else { continue }
            pages[page] = keys.mapValues { value in
                guard let item = value as? Object else { return .unavailable }
                let action = item["action"] as? String ?? item["type"] as? String ?? "device_cmd"
                if action == "activity_stop" { return .stop }
                if action == "activity_start", let id = identifier(item["activityId"]) { return .start(id) }
                guard action == "device_cmd",
                      let id = identifier(item["deviceId"]), let command = item["command"] as? String,
                      !command.isEmpty else { return .unavailable }
                var result = Command(deviceID: id, name: command)
                result.commandID = identifier(item["commandId"])
                result.transport = item["transport"] as? String
                result.plugin = item["plugin"] as? String
                return .send(result)
            }
        }
        return pages
    }

    public func assignment(_ key: String, activityID: String?, devices: [Device], activities: [Activity]) -> String? {
        for page in [activityID, "-1", "default"].compactMap({ $0 }) {
            guard let binding = pages[page]?[key] else { continue }
            switch binding {
            case .stop: return "Stop activity"
            case .start(let id): return activities.first { $0.id == id }.map { "Start " + $0.name } ?? "Activity unavailable"
            case .unavailable: return "Disabled or unsupported"
            case .send(let command):
                guard let device = devices.first(where: { $0.id == command.deviceID }) else { return "Device unavailable" }
                let entry = device.catalog.first { $0.name == command.name && (command.commandID == nil || command.commandID == $0.id) }
                return device.name + " · " + (entry?.label ?? command.name)
            }
        }
        return nil
    }

    /// Display only. Never use inferred aliases to describe physical assignments.
    public func matterLabels(activityID: String?, devices: [Device], ps3Only: Bool = false) -> [String] {
        var keys = pages["default"] ?? [:]
        keys.merge(pages["-1"] ?? [:]) { _, newer in newer }
        if let activityID { keys.merge(pages[activityID] ?? [:]) { _, newer in newer } }
        return keys.keys.sorted().compactMap { key in
            guard !ps3Only || key.hasPrefix("ps3:"), case .send(let cmd) = keys[key],
                  let device = devices.first(where: { $0.id == cmd.deviceID }),
                  device.plugin == "harmony-matter",
                  let entry = device.catalog.first(where: { $0.name == cmd.name }),
                  cmd.name.hasPrefix("Button"), let n = Int(cmd.name.dropFirst(6)),
                  n > 0, cmd.name == "Button\(n)" else { return nil }
            let button = key.hasPrefix("ps3:") ? String(key.dropFirst(4)).capitalized : key
            let label = entry.label ?? ""
            return button + " → " + (label.isEmpty ? cmd.name : label)
        }
    }

    public func deviceCommand(for key: String, device: Device) -> Command? {
        if let binding = devicePages[device.id]?[key] {
            if case .send(let command) = binding { return command }
            return nil
        }
        return command(for: key, activityID: nil, devices: [device])
    }

    /// Respect an explicit blank binding. Only guess keys absent from the map.
    public func command(for key: String, activityID: String?, devices: [Device]) -> Command? {
        if let activityID {
            for page in [activityID, "-1", "default"] {
                if let binding = pages[page]?[key] {
                    switch binding {
                    case .send(let value): return value
                    case .unavailable, .start, .stop: return nil
                    }
                }
            }
        }
        let aliases = ["VolumeMute":["mute","mutetoggle"], "Select":["ok","enter","confirm"], "Back":["return","goBack","previous"],
                       "VolumeUp":["volup","volplus"], "VolumeDown":["voldown","volminus"],
                       "ChannelUp":["chup"], "ChannelDown":["chdown"], "FastForward":["ff","forward"],
                       "PlayPause":["playpausetoggle","pauseplay"], "Mute":["volumemute","mutetoggle"]]
        func normalize(_ name: String) -> String { name.lowercased().filter { $0.isLetter || $0.isNumber } }
        var names = [key] + (aliases[key] ?? [])
        if key.hasPrefix("Direction") {
            let direction = String(key.dropFirst(9))
            names += [direction, "Cursor"+direction, "Arrow"+direction, "Nav"+direction]
        }
        let volume = key.hasPrefix("Volume") || key == "Mute"
        func rank(_ device: Device) -> Int {
            let type = (device.type + " " + device.name).lowercased()
            if ["audio","receiver","soundbar","amplifier"].contains(where: type.contains) { return volume ? 0 : 2 }
            if type.contains("television") || device.type.lowercased() == "tv" { return 1 }
            return volume ? 2 : 0
        }
        for device in devices.sorted(by: { rank($0) < rank($1) }) {
            for name in names {
                let matches = device.catalog.filter { normalize($0.name) == normalize(name) }
                if let match = matches.first {
                    // Combined IR/network devices can expose the same key twice.
                    // Require a mapping or an explicit catalog choice in that case.
                    guard matches.count == 1 else { return nil }
                    var result = Command(deviceID: device.id, name: match.name)
                    result.commandID = match.id
                    result.transport = match.transport
                    result.plugin = match.plugin
                    return result
                }
            }
        }
        return nil
    }
}
