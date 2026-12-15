import Foundation
import Security

/// A missing ID means an older Hub issued only a short-lived login session.
public struct HubAccess: Codable, Sendable, Equatable {
    public init(token: String, id: String?, unitID: String? = nil) {
        self.token = token
        self.id = id
        self.unitID = HubBinding.factoryID(unitID)
    }
    public let unitID: String?
    public let token: String
    public let id: String?
}

public struct HubKeychain: Sendable {
    public init(service: String) { self.service = service }
    let service: String

    private func query(_ origin: String) -> [String: Any] {
        var attributes: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: origin,
         kSecAttrSynchronizable as String: false]
        #if os(macOS)
        attributes[kSecUseDataProtectionKeychain as String] = true
        #endif
        return attributes
    }

    private enum Failure: LocalizedError {
        case unavailable
        var errorDescription: String? { "Cannot access this Hub’s saved sign-in. Please try again." }
    }

    public func read(_ origin: String) throws -> HubAccess? {
        var q = query(origin)
        q[kSecReturnData as String] = true
        var result: CFTypeRef?
        let status = SecItemCopyMatching(q as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let data = result as? Data,
              let access = try? JSONDecoder().decode(HubAccess.self, from: data),
              !access.token.isEmpty else { throw Failure.unavailable }
        return access
    }

    // An explicit login only follows a missing or revoked credential. Never
    // overwrite an existing device token and lose the ability to revoke it.
    public func add(_ access: HubAccess, for origin: String) throws {
        var q = query(origin)
        q[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
        q[kSecValueData as String] = try JSONEncoder().encode(access)
        guard SecItemAdd(q as CFDictionary, nil) == errSecSuccess else { throw Failure.unavailable }
    }

    public func remove(_ origin: String) throws {
        let status = SecItemDelete(query(origin) as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else { throw Failure.unavailable }
    }

    public func key(forUnitID unitID: String) -> String {
        "unit:" + unitID
    }

    public func read(unitID: String) throws -> HubAccess? {
        try read(key(forUnitID: unitID))
    }

    public func add(_ access: HubAccess, forUnitID unitID: String) throws {
        try add(access, for: key(forUnitID: unitID))
    }

    public func remove(unitID: String) throws {
        try remove(key(forUnitID: unitID))
    }
}
