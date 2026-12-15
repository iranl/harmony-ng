import Foundation
import Darwin

/// Only an authenticated status response may enroll a unit. A fresh address
/// lookup checks routing on a trusted LAN. TXT records never enroll a Hub.
public enum HubBinding {
    public static func factoryID(_ value: String?) -> String? {
        guard let value, value.utf8.count == 21,
              value.utf8.enumerated().allSatisfy({ $0.offset == 14 ? $0.element == 45 : (48...57).contains($0.element) })
        else { return nil }
        return value
    }

    static func numeric(_ host: String) -> Bool {
        var v4 = in_addr()
        var v6 = in6_addr()
        return inet_pton(AF_INET, host, &v4) == 1 || inet_pton(AF_INET6, host, &v6) == 1
    }

    static func matches(_ host: String, unit: String, resolve: (String) -> Set<String>) -> Bool {
        guard factoryID(unit) != nil else { return false }
        let name = "harmony-ng-\(unit).local"
        if host.lowercased().trimmingCharacters(in: CharacterSet(charactersIn: ".")) == name { return true }
        return numeric(host) && resolve(name) == [host]
    }

    private static func addresses(_ name: String) -> Set<String> {
        var head: UnsafeMutablePointer<addrinfo>?
        var hints = addrinfo()
        hints.ai_family = AF_INET
        guard getaddrinfo(name, nil, &hints, &head) == 0, let first = head else { return [] }
        defer { freeaddrinfo(first) }
        var result = Set<String>()
        while let item = head {
            var buffer = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            if getnameinfo(item.pointee.ai_addr, item.pointee.ai_addrlen, &buffer,
                           socklen_t(buffer.count), nil, 0, NI_NUMERICHOST) == 0 {
                result.insert(String(decoding: buffer.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))
            }
            head = item.pointee.ai_next
        }
        return result
    }

    public static func permits(_ origin: URL, unit: String?) async -> Bool {
        guard let host = origin.host(percentEncoded: false) else { return false }
        guard let unit else {
            // Legacy named origins remain exact. Never replay an unbound
            // legacy credential to a reassignable LAN address.
            return !numeric(host) || host == "127.0.0.1" || host == "::1"
        }
        return await Task.detached { matches(host, unit: unit, resolve: addresses) }.value
    }
}

extension HubKeychain {
    // Non-secret routing index. Keychain holds the sole copy of the grant.
    private var indexKey: String { service + ".unitOrigins.v1" }
    private var bindings: [String: String] {
        UserDefaults.standard.dictionary(forKey: indexKey) as? [String: String] ?? [:]
    }

    func unbind(_ unit: String) {
        UserDefaults.standard.set(bindings.filter { $0.value != unit }, forKey: indexKey)
    }

    public func bind(_ unit: String, to origin: String) {
        guard HubBinding.factoryID(unit) != nil else { return }
        var map = bindings.filter { $0.value != unit }
        map[origin] = unit
        UserDefaults.standard.set(map, forKey: indexKey)
    }

    public func localAccess(_ origin: String) throws -> HubAccess? {
        if let unit = bindings[origin] { return try read(unitID: unit) }
        return try read(origin)
    }

    public func removeLocal(_ origin: String) throws {
        var map = bindings
        if let unit = map.removeValue(forKey: origin) {
            try remove(unitID: unit)
            UserDefaults.standard.set(map, forKey: indexKey)
        }
        try remove(origin)
    }

    public func save(_ grant: HubAccess, at origin: String) throws {
        guard let unit = grant.unitID else { return try add(grant, for: origin) }
        try add(grant, forUnitID: unit)
        bind(unit, to: origin)
    }

    public func candidate(for url: URL) async throws -> HubAccess? {
        let origin = url.absoluteString
        let map = bindings
        // Restrict moves to the previously approved scheme and port.
        var match: String?
        for (old, unit) in map {
            guard let prior = URL(string: old), prior.scheme == url.scheme, prior.port == url.port,
                  await HubBinding.permits(url, unit: unit) else { continue }
            guard match == nil, map[origin] == nil || map[origin] == unit else { return nil }
            match = unit
        }
        if let match {
            guard let saved = try read(unitID: match), saved.unitID == match else { return nil }
            return saved
        }
        guard map[origin] == nil, await HubBinding.permits(url, unit: nil) else { return nil }
        return try read(origin)
    }
}
