import Foundation

// Display only. Neither TXT nor the hardware estimate participates in selecting
// an endpoint, verifying a peer, signing in or deciding what can be installed.
struct MemoryAdvertisement: Sendable {
    let id: String?
    let label: String?
    let expires: ContinuousClock.Instant

    static func identity(_ id: String?) -> String? {
        guard let id, !id.isEmpty, id.lowercased() != "unknown", id.utf8.count <= 128,
              id.utf8.allSatisfy({ (33...126).contains($0) }) else { return nil }
        return id
    }

    init(_ data: Data?, now: ContinuousClock.Instant = .now) {
        var fields = [String: String]()
        var bytes = (data ?? Data())[...]
        while let n = bytes.popFirst() {
            guard bytes.count >= n else { fields.removeAll(); break }
            let field = bytes.prefix(Int(n))
            bytes = bytes.dropFirst(Int(n))
            let key = String(decoding: field.prefix { $0 != 61 }, as: UTF8.self).lowercased()
            guard key == "id" || key == "ram_mb" else { continue }
            let value = field.drop(while: { $0 != 61 }).dropFirst()
            fields[key] = fields[key] == nil ? String(decoding: value, as: UTF8.self) : ""
        }
        id = Self.identity(fields["id"])
        switch fields["ram_mb"] {
        case "32": label = "32 MB RAM"
        case "64": label = "64 MB RAM"
        default: label = nil
        }
        expires = now.advanced(by: .seconds(60))
    }
}

@MainActor
final class HubMemory {
    static let shared = HubMemory()
    private var live: [UUID: MemoryAdvertisement] = [:]
    private var confirmed: [String: String] = [:]

    func update(_ key: UUID, _ ad: MemoryAdvertisement?) { live[key] = ad }

    func confirm(_ id: String?, _ label: String) {
        guard let id = MemoryAdvertisement.identity(id), label != "RAM unknown" else { return }
        confirmed[id] = label
    }

    func prior(_ id: String?, now: ContinuousClock.Instant = .now) -> String? {
        guard let id = MemoryAdvertisement.identity(id) else { return nil }
        let hints = Set(live.values.filter { $0.id == id && $0.expires > now }.compactMap(\.label))
        return hints.count == 1 ? hints.first : confirmed[id]
    }

    func picker(_ key: UUID, now: ContinuousClock.Instant = .now) -> String {
        guard let ad = live[key], ad.expires > now else { return "RAM unknown" }
        return ad.label ?? ad.id.flatMap { confirmed[$0] } ?? "RAM unknown"
    }
}

#if os(macOS) || os(tvOS) || os(visionOS)
import Combine

/// Each browser registration owns its hint. A delayed callback from a removed
/// service cannot modify a replacement with the same advertised name.
@MainActor
public final class HubDiscovery: NSObject, ObservableObject, @preconcurrency NetServiceBrowserDelegate,
    @preconcurrency NetServiceDelegate {
    private var browser: NetServiceBrowser?
    private var services: [String: NetService] = [:]
    private var keys: [String: UUID] = [:]
    private var refresh: [String: Task<Void, Never>] = [:]
    @Published public private(set) var results: [String: String] = [:]
    @Published public private(set) var unavailable = false

    public func start() {
        stop()
        unavailable = false
        let browser = NetServiceBrowser()
        self.browser = browser
        browser.delegate = self
        browser.searchForServices(ofType: "_harmony-ng._tcp.", inDomain: "local.")
    }

    public func stop() {
        browser?.delegate = nil
        browser?.stop()
        browser = nil
        for name in Array(services.keys) { remove(name) }
    }

    private func remove(_ name: String) {
        refresh.removeValue(forKey: name)?.cancel()
        if let key = keys.removeValue(forKey: name) { HubMemory.shared.update(key, nil) }
        if let service = services.removeValue(forKey: name) {
            service.delegate = nil
            service.stopMonitoring()
            service.stop()
        }
        results.removeValue(forKey: name)
    }

    public func ramLabel(for address: String) -> String {
        let matches = results.filter { $0.value == address }
        guard matches.count == 1, let name = matches.first?.key, let key = keys[name] else { return "RAM unknown" }
        return HubMemory.shared.picker(key)
    }

    public func netServiceBrowser(_ browser: NetServiceBrowser, didNotSearch errorDict: [String: NSNumber]) {
        guard self.browser === browser else { return }
        stop()
        unavailable = true
    }

    public func netServiceBrowser(_ browser: NetServiceBrowser, didFind service: NetService, moreComing: Bool) {
        guard self.browser === browser else { return }
        remove(service.name)
        services[service.name] = service
        service.delegate = self
        service.resolve(withTimeout: 6)
    }

    public func netServiceBrowser(_ browser: NetServiceBrowser, didRemove service: NetService, moreComing: Bool) {
        guard self.browser === browser else { return }
        remove(service.name)
    }

    public func netServiceDidResolveAddress(_ sender: NetService) {
        guard services[sender.name] === sender, let host = sender.hostName, sender.port > 0 else { return }
        let address = host.trimmingCharacters(in: CharacterSet(charactersIn: ".")) + ":\(sender.port)"
        #if os(visionOS)
        results[sender.name] = address
        #else
        results[sender.name] = "http://" + address
        #endif
        sender.startMonitoring()
        update(sender, sender.txtRecordData())
    }

    public func netService(_ sender: NetService, didUpdateTXTRecord data: Data) {
        guard services[sender.name] === sender, results[sender.name] != nil else { return }
        update(sender, data)
    }

    private func update(_ sender: NetService, _ data: Data?) {
        let name = sender.name
        let key = keys[name] ?? UUID()
        keys[name] = key
        HubMemory.shared.update(key, MemoryAdvertisement(data))
        objectWillChange.send()
        refresh[name]?.cancel()
        refresh[name] = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(60)) } catch { return }
            guard let self, self.keys[name] == key else { return }
            HubMemory.shared.update(key, nil)
            self.objectWillChange.send()
            self.services[name]?.resolve(withTimeout: 6)
        }
    }
}
#endif
