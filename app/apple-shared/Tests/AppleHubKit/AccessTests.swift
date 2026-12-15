import Foundation
import Testing
@testable import AppleHubKit

private let issued = HubAccess(token: "pat_" + String(repeating: "a", count: 32), id: "tok_0123abcd")
private let temporary = HubAccess(token: "test-session", id: nil)

private final class LocalStore: HubAccessStore, @unchecked Sendable {
    private let lock = NSLock()
    private var value: HubAccess?
    let readOnly: Bool
    init(_ saved: HubAccess? = nil, readOnly: Bool = false) {
        value = saved
        self.readOnly = readOnly
    }
    var saved: HubAccess? { lock.withLock { value } }
    func bind(_ unit: String, to origin: String) {}
    func candidate(for url: URL) async throws -> HubAccess? { saved }
    func save(_ grant: HubAccess, at origin: String) throws {
        try lock.withLock {
            guard !readOnly, value == nil else { throw CocoaError(.fileWriteNoPermission) }
            value = grant
        }
    }
    func forget(_ grant: HubAccess, at origin: String) throws {
        try lock.withLock {
            guard !readOnly else { throw CocoaError(.fileWriteNoPermission) }
            if grant == value { value = nil }
        }
    }
}

private final class AccountFixture: URLProtocol, @unchecked Sendable {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let url = request.url!
        let which = url.host!
        let header = request.value(forHTTPHeaderField: "Authorization")
        var code = 200, body = #"{"ok":true}"#
        switch (request.httpMethod, url.path) {
        case ("POST", "/api/auth/token"):
            #expect(header == nil)
            if which == "limited.invalid" {
                code = 429
                body = #"{"error":"Wait before signing in","retry_after":21}"#
            } else {
                body = #"{"access_token":"test-session","expires_in":86400}"#
            }
        case ("GET", "/api/auth/me"):
            #expect(header != nil)
            if which == "offline.invalid" {
                client?.urlProtocol(self, didFailWithError: URLError(.networkConnectionLost))
                return
            }
            if which == "revoked.invalid" || (which == "stale.invalid" && header == "Bearer " + issued.token) {
                code = 401
            } else if which == "denied.invalid" { code = 403 }
            body = which == "invalid.invalid" ? #"{"authenticated":1,"auth_enabled":true}"#
                                             : #"{"authenticated":true,"auth_enabled":true}"#
        case ("GET", "/api/status"):
            body = #"{"hub_name":"Studio","role":"user","auth_enabled":true}"#
        case ("POST", "/api/auth/tokens"):
            #expect(header == "Bearer test-session")
            switch which {
            case "legacy.invalid": code = 404
            case "full.invalid":
                code = 409
                body = #"{"error":"No free token slots"}"#
            case "uncertain.invalid": code = 503
            case "saved.invalid", "local.invalid", "storage.invalid", "stale.invalid", "failure.invalid":
                code = 201
                body = #"{"id":"tok_0123abcd","token":"\#(issued.token)","role":"user"}"#
            default: Issue.record("Unexpected creation request")
            }
        case ("POST", "/api/auth/logout"):
            #expect(header == "Bearer test-session")
            if which == "unclear.invalid" { body = #"{"ok":1}"# }
        case ("DELETE", "/api/auth/tokens"):
            #expect(url.query == "id=tok_0123abcd")
            let rollback = ["storage.invalid", "failure.invalid"].contains(which)
            #expect(header == "Bearer " + (rollback ? temporary.token : issued.token))
            if which == "local.invalid" || which == "failure.invalid" { body = "{}" }
        default: Issue.record("Unexpected request")
        }
        client?.urlProtocol(self, didReceive: HTTPURLResponse(url: url, statusCode: code, httpVersion: nil,
                                                             headerFields: nil)!, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(body.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }
}

private func account(_ host: String, _ storage: LocalStore) throws -> HubClient {
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [AccountFixture.self]
    return try HubClient(address: host + ".invalid", accessStore: storage, session: URLSession(configuration: config))
}

@Test func oneTimeLoginNeverCreatesAGrant() async throws {
    let storage = LocalStore()
    let client = try account("once", storage)
    #expect(try await client.resume() == nil)
    let login = try await client.signIn(username: "viewer", password: "fixture")
    #expect(login.access == .once)
    #expect(storage.saved == nil)
    #expect(try await client.signOut() == .sessionEnded)
    #expect(try await client.signOut() == .noAccess)
    await #expect(throws: HubError.unauthorized) { try await client.status() }
}

@Test func sharedRememberResumeAndRevoke() async throws {
    for host in ["saved", "legacy", "local"] {
        let storage = LocalStore()
        let client = try account(host, storage)
        let result = try await client.signIn(username: "viewer", password: "fixture", rememberAs: "Living room")
        #expect(!result.status.isAdmin)
        #expect(result.access == (host == "legacy" ? .temporaryOnly : .remembered))
        #expect(storage.saved == (host == "legacy" ? temporary : issued))
        await client.disconnect()
        await #expect(throws: HubError.sessionReplaced) { try await client.status() }
        let next = try account(host, storage)
        let resumed = try await next.resume()
        #expect(resumed?.access == result.access)
        let outcome: HubSignOut = host == "saved" ? .tokenRevoked : (host == "legacy" ? .sessionEnded : .localOnly)
        #expect(try await next.signOut() == outcome)
        #expect(storage.saved == nil)
    }
}

@Test func failureToRememberNeverClaimsSuccess() async throws {
    let cases: [(String, HubSignIn.Reason)] = [("storage", .storageUnavailable), ("failure", .checkHubTokens),
                                              ("full", .tokenConflict), ("uncertain", .checkHubTokens)]
    for (host, reason) in cases {
        let storage = LocalStore(readOnly: true)
        let client = try account(host, storage)
        let result = try await client.signIn(username: "viewer", password: "fixture", rememberAs: "Office")
        #expect(result.access == .notRemembered(reason))
        #expect(storage.saved == nil)
        #expect(await client.sessionToken() == temporary.token)
        #expect(try await client.signOut() == .sessionEnded)
    }
}

@Test func aRejectedGrantIsDifferentFromAnOutageOrRestrictedAccess() async throws {
    for host in ["offline", "revoked", "denied"] {
        let storage = LocalStore(issued)
        let client = try account(host, storage)
        do {
            _ = try await client.resume()
            Issue.record("Unexpectedly restored access")
        } catch {
            switch host {
            case "offline": #expect(HubError.isUnavailable(error))
            case "denied": #expect(error as? HubError == .http(403))
            default: #expect(error as? HubError == .unauthorized)
            }
        }
        #expect(storage.saved == (host == "revoked" ? nil : issued))
    }
}

@Test func failedTokenProbeCannotExposeControls() async throws {
    let storage = LocalStore()
    let client = try account("stale", storage)
    await #expect(throws: HubError.unauthorized) {
        _ = try await client.signIn(username: "viewer", password: "fixture", rememberAs: "Office")
    }
    #expect(storage.saved == nil)
    #expect(await client.sessionToken() == nil)
}

@Test func loginLockoutReachesClient() async throws {
    let client = try account("limited", LocalStore())
    await #expect(throws: HubError.rateLimited(retryAfter: 21, message: "Wait before signing in")) {
        _ = try await client.signIn(username: "viewer", password: "fixture")
    }
}

@Test func malformedBooleansCannotConfirmAuthenticationOrLogout() async throws {
    let storage = LocalStore()
    let client = try account("invalid", storage)
    await #expect(throws: HubError.self) {
        _ = try await client.signIn(username: "viewer", password: "fixture", rememberAs: "Studio")
    }
    #expect(storage.saved == nil)
    #expect(await client.sessionToken() == nil)

    let uncertain = try account("unclear", storage)
    _ = try await uncertain.signIn(username: "viewer", password: "fixture")
    #expect(try await uncertain.signOut() == .localOnly)
}

@Test func replacingAGrantProtectsTheNewGrantDuringSignOut() async throws {
    let storage = LocalStore(issued)
    let client = try account("saved", storage)
    _ = try await client.resume()
    let origin = client.origin.absoluteString
    try storage.forget(issued, at: origin)
    try storage.save(temporary, at: origin)
    #expect(try await client.signOut() == .tokenRevoked)
    #expect(storage.saved == temporary)
}
