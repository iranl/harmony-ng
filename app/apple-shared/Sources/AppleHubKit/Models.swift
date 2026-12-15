import CoreFoundation
import Foundation

typealias Object = [String: Any]
func identifier(_ value: Any?) -> String? {
    value as? String ?? (value as? Int).map(String.init)
}

/// Hub-wide issuance rules, never a countdown or proof of the caller's grant type.
public struct AccessPolicy: Decodable, Sendable, Equatable {
    public let version: Int
    public let sessionTTLSeconds: Int
    public let sliding: Bool
    public let personalTokensExpire: Bool
    enum CodingKeys: String, CodingKey {
        case version, sessionTTLSeconds = "session_ttl_seconds"
        case sliding = "session_sliding", personalTokensExpire = "pat_expires"
    }

    static func read(_ raw: Any?) -> Self? {
        guard let raw = raw as? Object,
              let data = try? JSONSerialization.data(withJSONObject: raw),
              let policy = try? JSONDecoder().decode(Self.self, from: data),
              policy.version == 1, policy.sessionTTLSeconds > 0 else { return nil }
        return policy
    }

    public var detail: String {
        let seconds = sessionTTLSeconds
        let duration = seconds % 3600 == 0 ? "\(seconds / 3600) h" : "\(seconds) s"
        let session = sliding ? "Sliding session limit" : "Session limit from sign-in"
        let token = personalTokensExpire ? "" : " Device tokens have no automatic expiry."
        return "\(session) · \(duration). Access can end earlier.\(token)"
    }
}

public enum HubRAM: Int, Sendable {
    case unknown = 0, mb32 = 32, mb64 = 64
    public var label: String { self == .unknown ? "RAM unknown" : "\(rawValue) MB RAM" }
}

public struct HubStatus: Sendable {
    public let identity: String?
    public let firmware: String
    public let memory: HubRAM
    public var ramLabel: String { memory.label }

    // Linux MemTotal is usable KiB. Reserved memory varies by model.
    static func ram(_ value: Any?) -> HubRAM {
        guard let n = value as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID(),
              let kb = value as? Int else { return .unknown }
        switch kb {
        case 24576...32768: return .mb32
        case 57344...65536: return .mb64
        default: return .unknown
        }
    }

    public let policy: AccessPolicy?
    public let name: String
    public let isAdmin: Bool
}
public struct ActivityState: Sendable, Equatable {
    public let id: String
    public let state: Int
    public var transitioning: Bool { state == 1 || state == 3 }
}
extension ActivityState {
    // JSONSerialization bridges both numbers and booleans to NSNumber.
    private static func isBoolean(_ value: Any?) -> Bool {
        guard let number = value as? NSNumber else { return false }
        return CFGetTypeID(number) == CFBooleanGetTypeID()
    }

    /// The REST activity and the nested WebSocket activity_state have the same fields.
    public init?(payload: [String: Any]) {
        guard !Self.isBoolean(payload["activity"]), !Self.isBoolean(payload["state"]),
              let id = identifier(payload["activity"]), !id.isEmpty,
              let state = payload["state"] as? Int, (0...3).contains(state) else { return nil }
        self.init(id: id, state: state)
    }

    /// A reconnect snapshot may have no timer, or a timer for a different activity.
    public func remainingSleepSeconds(_ timer: [String: Any]?) -> Int? {
        guard state == 2, id != "-1", let timer, Self.isBoolean(timer["active"]),
              timer["active"] as? Bool == true, !Self.isBoolean(timer["activity"]),
              !Self.isBoolean(timer["remainingS"]),
              identifier(timer["activity"]) == id, let seconds = timer["remainingS"] as? Int,
              (1...14400).contains(seconds) else { return nil }
        return seconds
    }
}

public struct Activity: Identifiable, Sendable, Hashable {
    public let id, name, icon: String
    public let deviceIDs: [String]
    public let settings: ActivitySettings?
    init?(_ json: Object) {
        guard let key = identifier(json["id"]) else { return nil }
        id = key
        name = json["name"] as? String ?? key
        icon = json["icon"] as? String ?? ""
        deviceIDs = (json["deviceIds"] as? [Any] ?? []).compactMap(identifier)
        settings = ActivitySettings(json)
    }
}
/// A command name alone can be ambiguous on a combined device.
public struct DeviceCommand: Sendable, Hashable {
    public let name: String
    public let label, id, transport, plugin: String?

    init?(_ raw: Any) {
        let command = raw as? Object
        guard let name = command?["name"] as? String ?? raw as? String, !name.isEmpty else { return nil }
        self.name = name
        label = command?["label"] as? String
        id = identifier(command?["id"])
        transport = command?["transport"] as? String
        plugin = command?["plugin"] as? String
    }
}

public struct Device: Identifiable, Sendable, Hashable {
    public let id, name, type: String
    public let plugin: String?
    public let catalog: [DeviceCommand]
    public let manufacturer, model: String
    public let commands: [String]
    public let settings: DeviceSettings
    init?(_ json: Object) {
        guard let key = identifier(json["id"]) else { return nil }
        id = key
        name = json["name"] as? String ?? key
        settings = DeviceSettings(json)
        type = json["type"] as? String ?? ""
        manufacturer = json["manufacturer"] as? String ?? ""
        model = json["model"] as? String ?? ""
        plugin = json["plugin"] as? String
        catalog = (json["commands"] as? [Any] ?? []).compactMap(DeviceCommand.init)
        commands = catalog.map(\.name)
    }
}
public struct Remote: Identifiable, Sendable {
    public let id: Int
    public let name, model: String
    public let hasScreen: Bool
    public let linkSummary: String
    let identity: String?
    public var removable: Bool { identity != nil && (1...6).contains(id) }
    public let battery: Int?
    init?(_ json: Object) {
        guard let slot = json["slot"] as? Int, json["active"] as? Bool == true || !(json["remote_id"] as? String ?? "").isEmpty else { return nil }
        id = slot
        let address = json["rf_address"] as? String ?? ""
        let serial = identifier(json["remote_id"]) ?? ""
        if address.count == 8, address.allSatisfy(\.isHexDigit), address != "00000000" {
            identity = "rf-" + address
        } else if !serial.isEmpty, !["none","unknown","0"].contains(serial.lowercased()) {
            identity = "id-" + serial
        } else { identity = nil }
        model = json["model"] as? String ?? "Harmony"
        name = json["name"] as? String ?? model
        hasScreen = json["has_screen"] as? Bool == true
        if let seconds = (json["link"] as? Object)?["last_seen_s"] as? Int, seconds >= 0 {
            linkSummary = seconds <= 60 ? "Seen recently" : "Last seen \(seconds / 60) min ago"
        } else { linkSummary = "Link unknown" }
        battery = (json["battery"] as? Object)?["percent"] as? Int
    }
}
public struct BluetoothStatus: Sendable {
    public let paired, pairing, connected, enabled: Bool
    let bdAddress: String?
    public let hasHandset, handsetConnected, scopedMapping: Bool
    public var mappingAdvice: String {
        if scopedMapping { return "Map PS3 buttons in Companion on iPhone, iPad or Mac." }
        return hasHandset ? "Shared Bluetooth mapping. Editing is unavailable with both handsets paired." :
            "Legacy shared Bluetooth mapping. Review assignments on iPhone, iPad or Mac."
    }
    init(_ json: Object) {
        func realAddress(_ value: Any?) -> Bool {
            (value as? String ?? "").contains { $0.isHexDigit && $0 != "0" }
        }
        let remote = json["remote"] as? Object
        hasHandset = realAddress(json["target"]) || realAddress(remote?["addr"])
        handsetConnected = remote?["connected"] as? Bool == true
        let bd = json["bd_remote"] as? Object
        scopedMapping = (bd?["scoped_mapping"] as? NSNumber).map {
            CFGetTypeID($0) == CFBooleanGetTypeID() && $0.boolValue
        } ?? false
        bdAddress = bd?["addr"] as? String
        paired = realAddress(bd?["addr"])
        pairing = bd?["pairing"] as? Bool == true
        connected = bd?["connected"] as? Bool == true
        enabled = json["running"] as? Bool != false && json["enabled"] as? Bool != false
    }
}
