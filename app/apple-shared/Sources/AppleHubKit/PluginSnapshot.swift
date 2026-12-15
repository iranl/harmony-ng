import CoreFoundation
import Foundation

/// One read of /api/plugins. A sample describes current usage, never install eligibility.
/// Do not retain the raw plugin configuration or use its labels as action routes.
public struct PluginSnapshot: Sendable, Equatable {
    public struct Item: Identifiable, Sendable, Equatable {
        public enum State: String, Sendable {
            case running = "Running", disabled = "Disabled", stopped = "Not running"
            case incompatible = "Incompatible", unknown = "Status unknown"
        }

        public let id, name: String
        public let state: State
        public let isInput, pending: Bool
        public let ramBytes, storageBytes: UInt64?

        public var usage: String {
            [ramBytes.map { PluginSnapshot.size($0) + " RAM" },
             storageBytes.map { PluginSnapshot.size($0) + " stored" }].compactMap { $0 }.joined(separator: " · ")
        }
    }

    public let items: [Item]
    public let ramAvailable, storageFree: UInt64?

    struct Measure: Identifiable {
        let id, title, value, summary, symbol: String
    }

    var measures: [Measure] {
        var result = [Measure]()
        if let ramAvailable {
            let amount = Self.size(ramAvailable)
            result.append(Measure(id: "plugin-ram", title: "Available RAM", value: amount,
                                  summary: amount + " RAM available", symbol: "memorychip"))
        }
        if let storageFree {
            let amount = Self.size(storageFree)
            result.append(Measure(id: "plugin-storage", title: "Free storage", value: amount,
                                  summary: amount + " storage free", symbol: "internaldrive"))
        }
        return result
    }

    public var capacity: [String] { measures.map(\.summary) }

    static func size(_ n: UInt64) -> String {
        if n == 0 { return "0 KB" }
        if n < 1024 { return "<1 KB" }
        if n < 1_048_576 { return "\(n / 1024) KB" }
        return String(format: "%.1f MB", Double(n) / 1_048_576)
    }

    init(_ response: Object) throws {
        func count(_ raw: Any?) -> UInt64? {
            guard let value = raw as? NSNumber, CFGetTypeID(value) != CFBooleanGetTypeID() else { return nil }
            return UInt64(value.stringValue)
        }
        func kib(_ raw: Any?) -> UInt64? {
            guard let n = count(raw), n <= UInt64.max / 1024 else { return nil }
            return n * 1024
        }
        func flag(_ raw: Any?) -> Bool? {
            guard let n = raw as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { return nil }
            return n.boolValue
        }
        func valid(_ free: UInt64?, _ total: UInt64?) -> UInt64? {
            guard let total, total > 0, let free, free <= total else { return nil }
            return free
        }
        let storage = response["storage"] as? Object
        storageFree = valid(count(storage?["free_bytes"]), count(storage?["total_bytes"]))
        ramAvailable = valid(kib(response["mem_available_kb"]), kib(response["mem_total_kb"]))
        guard let rows = response["plugins"] as? [Object] else { throw HubError.invalidResponse }
        var seen: Set<String> = []
        items = try rows.map { row in
            guard let id = row["id"] as? String, !id.isEmpty, seen.insert(id).inserted else {
                throw HubError.invalidResponse
            }
            let state: Item.State
            if flag(row["compatible"]) == false { state = .incompatible }
            else if flag(row["enabled"]) == false { state = .disabled }
            else if let running = flag(row["running"]) { state = running ? .running : .stopped }
            else { state = .unknown }
            let input = (row["manifest"] as? Object)?["kind"] as? String == "remote" || id == "ps3-bd-remote"
            let name = (row["name"] as? String)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            let rss = kib(row["rss_kb"])
            return Item(id: id, name: name.isEmpty ? id : name, state: state, isInput: input,
                        pending: flag(row["update_pending"]) == true,
                        ramBytes: state == .running && rss != 0 ? rss : nil,
                        storageBytes: count(row["size_bytes"]))
        }
    }
}

extension HubClient {
    public func pluginSnapshot() async throws -> PluginSnapshot {
        try PluginSnapshot(await request("plugins"))
    }
}
