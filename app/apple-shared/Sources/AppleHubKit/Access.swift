import Foundation

/// A remembered sign-in can expire on older Hubs. The UI must distinguish it from a device token.
public enum HubSignIn: Equatable, Sendable {
    case once, remembered, temporaryOnly
    case notRemembered(Reason)
    public enum Reason: Equatable, Sendable {
        case storageUnavailable, tokenConflict, checkHubTokens
    }
}

public enum HubSignOut: Equatable, Sendable {
    case noAccess, sessionEnded, tokenRevoked, localOnly
}

/// The store must return only an access grant bound to this Hub and its approved transport.
/// Saving must not replace a grant. Forgetting must never erase a replacement grant.
public protocol HubAccessStore: Sendable {
    func candidate(for url: URL) async throws -> HubAccess?
    func save(_ grant: HubAccess, at origin: String) throws
    func bind(_ unit: String, to origin: String)
    func forget(_ grant: HubAccess, at origin: String) throws
}

extension HubKeychain: HubAccessStore {
    public func forget(_ grant: HubAccess, at origin: String) throws {
        if let unit = grant.unitID {
            guard try read(unitID: unit) == grant else { return }
            try remove(unitID: unit)
            unbind(unit)
        } else if try read(origin) == grant {
            try remove(origin)
        }
    }
}

extension HubClient {
    /// Set rememberAs only after the owner explicitly chooses to remember this Hub.
    public func signIn(username: String, password: String, rememberAs name: String? = nil)
        async throws -> (status: HubStatus, access: HubSignIn) {
        try beginAccessChange()
        defer { changingAccess = false }
        guard sessionToken() == nil else { throw HubError.sessionActive }
        try await login(username: username, password: password)
        let status: HubStatus
        do {
            status = try await self.status()
            try Task.checkCancellation()
        } catch {
            // A password exchange alone does not establish identity or authorize a device grant.
            clearSession()
            throw error
        }
        guard let name else { return (status, .once) }
        guard let store = accessStore, !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            return (status, .notRemembered(.storageUnavailable))
        }
        let result = try await remember(name: name, status: status, store: store)
        // A new grant can have a different role. Verify it before exposing any controls.
        if result == .remembered {
            do { return (try await self.status(), result) }
            catch {
                clearSession()
                throw error
            }
        }
        return (status, result)
    }

    private func remember(name: String, status: HubStatus, store: any HubAccessStore) async throws -> HubSignIn {
        let unit = HubBinding.factoryID(status.identity)
        let grant: HubAccess
        do {
            let issued = try await createDeviceToken(name: name, isAdmin: status.isAdmin)
            grant = HubAccess(token: issued.token, id: issued.id, unitID: unit)
        } catch let error as HubError where [404, 405, 501].contains(error.statusCode) {
            guard let token = sessionToken() else { throw HubError.unauthorized }
            grant = HubAccess(token: token, id: nil, unitID: unit)
        } catch let error as HubError where error.statusCode == 409 {
            return .notRemembered(.tokenConflict)
        } catch HubError.unauthorized {
            throw HubError.unauthorized
        } catch HubError.sessionReplaced {
            throw HubError.sessionReplaced
        } catch {
            try Task.checkCancellation()
            // A timed-out POST may have succeeded. Never repeat it or claim that it failed.
            return .notRemembered(.checkHubTokens)
        }

        do {
            try Task.checkCancellation()
            try store.save(grant, at: origin.absoluteString)
        } catch {
            if let id = grant.id {
                do { try await revokeDeviceToken(id: id) }
                catch HubError.unauthorized { throw HubError.unauthorized }
                catch HubError.sessionReplaced { throw HubError.sessionReplaced }
                catch { return .notRemembered(.checkHubTokens) }
            }
            try Task.checkCancellation()
            return .notRemembered(.storageUnavailable)
        }
        guard grant.id != nil else {
            remembered = grant
            return .temporaryOnly
        }

        // This logout ends only the short-lived login. Never use it to revoke a device token.
        try? await logout()
        guard !disconnected else { throw HubError.sessionReplaced }
        resumeSession(token: grant.token, unitID: unit)
        remembered = grant
        return .remembered
    }

    /// A missing grant is normal. A transient failure must leave the saved grant available.
    public func resume() async throws -> (status: HubStatus, access: HubSignIn)? {
        try beginAccessChange()
        defer { changingAccess = false }
        guard sessionToken() == nil else { throw HubError.sessionActive }
        guard let store = accessStore else { return nil }
        let candidate = try await store.candidate(for: origin)
        try Task.checkCancellation()
        guard !disconnected else { throw HubError.sessionReplaced }
        guard let grant = candidate else { return nil }
        guard !grant.token.isEmpty, grant.token.hasPrefix("pat_") == (grant.id != nil),
              grant.id.map(Self.validTokenID) ?? true else { throw HubError.invalidResponse }
        resumeSession(token: grant.token, unitID: grant.unitID)
        do {
            let status = try await self.status()
            try Task.checkCancellation()
            if let unit = grant.unitID { store.bind(unit, to: origin.absoluteString) }
            remembered = grant
            return (status, grant.id == nil ? .temporaryOnly : .remembered)
        } catch {
            clearSession()
            if error as? HubError == .unauthorized {
                try store.forget(grant, at: origin.absoluteString)
            }
            throw error
        }
    }

    /// Forget this session locally first. Report a remote change only after an explicit confirmation.
    public func signOut() async throws -> HubSignOut {
        try beginAccessChange()
        defer { changingAccess = false }
        let grant = remembered
        if let grant { try accessStore?.forget(grant, at: origin.absoluteString) }
        defer { clearSession() }
        guard sessionToken() != nil else { return grant == nil ? .noAccess : .localOnly }
        do {
            if let id = grant?.id {
                try await revokeDeviceToken(id: id)
                return .tokenRevoked
            }
            try await logout()
            return .sessionEnded
        } catch {
            return .localOnly
        }
    }

    /// Call before switching Hubs. Never replay a command or sign out a Hub just because its view closed.
    public func disconnect() {
        disconnected = true
        clearSession()
    }

    private func beginAccessChange() throws {
        guard !disconnected else { throw HubError.sessionReplaced }
        guard !changingAccess else { throw HubError.accessInProgress }
        changingAccess = true
    }
}
