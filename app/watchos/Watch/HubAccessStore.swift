import AppleHubKit
import Foundation

/// Keychain stores the credential. Preferences hold only routing metadata.
@MainActor struct HubAccessStore {
    let defaults: UserDefaults
    let keychain: HubKeychain
    let transport: URLSession

    init(defaults: UserDefaults = .standard,
         service: String = "com.avias8.harmonyng.watch.hub",
         transport: URLSession = URLSession(configuration: .ephemeral)) {
        self.defaults = defaults
        self.keychain = HubKeychain(service: service)
        self.transport = transport
    }

    func client(for address: String) throws -> HubClient {
        let api = try HubClient(address: address, session: transport)
        // The association host is exclusively a password-manager identifier.
        guard let host = api.origin.host(percentEncoded: false)?.lowercased(),
              host.trimmingCharacters(in: CharacterSet(charactersIn: ".")) != URL(string: hubPasswordSite)?.host
        else { throw HubError.invalidAddress }
        return api
    }

    var recent: [String] { defaults.stringArray(forKey: "hubs") ?? [] }
    var last: String? { defaults.string(forKey: "lastHub") }
    func name(for origin: String) -> String? {
        defaults.dictionary(forKey: "names")?[origin] as? String
    }

    func record(origin: String, name: String, reopen: Bool) {
        var names = defaults.dictionary(forKey: "names") as? [String: String] ?? [:]
        names[origin] = name
        let all = [origin] + recent.filter { $0 != origin }
        // Retain older remembered addresses so users can explicitly revoke them.
        let kept = Array(all.prefix(6)) + all.dropFirst(6).filter {
            (try? keychain.localAccess($0) != nil) ?? true
        }
        defaults.set(kept, forKey: "hubs")
        defaults.set(names.filter { kept.contains($0.key) }, forKey: "names")
        defaults.set(reopen ? origin : nil, forKey: "lastHub")
    }

    func stopReopening(_ origin: String) {
        if last == origin { defaults.removeObject(forKey: "lastHub") }
    }

    func removeAddress(_ origin: String) {
        stopReopening(origin)
        defaults.set(recent.filter { $0 != origin }, forKey: "hubs")
        var names = defaults.dictionary(forKey: "names")
        names?[origin] = nil
        defaults.set(names, forKey: "names")
    }

    /// On failure keep the existing in-memory session usable. Never retry token creation.
    func remember(_ api: HubClient, admin: Bool, unit: String?) async -> (saved: Bool, note: String?) {
        let origin = api.origin.absoluteString
        do {
            let issued = try await api.createDeviceToken(name: "Harmony-NG · Apple Watch", isAdmin: admin)
            do {
                try keychain.save(HubAccess(token: issued.token, id: issued.id, unitID: unit), at: origin)
            } catch {
                do { try await api.revokeDeviceToken(id: issued.id) }
                catch { return (false, "Signed in once. Remove the unused Apple Watch token in Hub settings.") }
                return (false, "Signed in once. Keychain couldn’t save access.")
            }
            try? await api.logout()
            await api.resumeSession(token: issued.token, unitID: HubBinding.factoryID(unit))
            return (true, nil)
        } catch HubError.http(let code) where [404, 405, 501].contains(code) {
            // Older firmware supports only short-lived sessions.
            if let token = await api.sessionToken(),
               (try? keychain.save(HubAccess(token: token, id: nil, unitID: unit), at: origin)) != nil {
                return (true, "This Hub can only remember a temporary session. Sign in again when it expires.")
            }
        } catch {
            // An ambiguous server response may mean a token already exists.
        }
        return (false, "Signed in once. Check the Hub’s access tokens to remember this watch.")
    }

    /// Remove local access first, even when the Hub is offline.
    func revoke(_ origin: String) async throws -> String? {
        let stored = try keychain.localAccess(origin)
        try keychain.removeLocal(origin)
        stopReopening(origin)
        guard let stored else { return nil }
        do {
            let api = try client(for: origin)
            guard await HubBinding.permits(api.origin, unit: stored.unitID) else { throw HubError.invalidAddress }
            await api.resumeSession(token: stored.token, unitID: stored.unitID)
            if let id = stored.id { try await api.revokeDeviceToken(id: id) }
            else { try await api.logout() }
        } catch {
            return "Removed from this watch. Check the Apple Watch token in Hub settings when online."
        }
        return nil
    }
}
