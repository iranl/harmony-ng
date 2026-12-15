import AppleHubKit
import XCTest
@testable import HarmonyTV

// Every request is intercepted, including logout and revocation. The mock
// session and device token are deliberately accepted by only one origin.
private final class HubStub: URLProtocol, @unchecked Sendable {
    static let lock = NSLock()
    nonisolated(unsafe) static var writes = [String]()
    static let token = "pat_" + String(repeating: "1", count: 32)
    static let origin = "http://living.invalid:8089"
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let url = request.url!
        let auth = request.value(forHTTPHeaderField: "Authorization")
        let mode = request.value(forHTTPHeaderField: "Test-Mode")
        var status = 200
        var json = #"{"ok":true}"#
        let admin = mode != "operator"
        let role = admin ? "admin" : "user"
        if !url.absoluteString.hasPrefix(Self.origin + "/") {
            XCTAssertNil(auth)
            status = 401
        } else if mode == "offline" {
            status = 503
        } else if mode == "open" && url.path == "/api/status" {
            XCTAssertNil(auth)
            json = #"{"hub_name":"Living Room","auth_enabled":false}"#
        } else if url.path == "/api/auth/token" {
            XCTAssertEqual(request.httpMethod, "POST")
            XCTAssertNil(auth)
            json = #"{"access_token":"temporary"}"#
        } else if (auth == nil && mode != "open") || mode == "revoked" {
            status = 401
        } else {
            switch url.path {
            case "/api/auth/tokens" where request.httpMethod == "POST":
                XCTAssertEqual(auth, "Bearer temporary")
                if mode == "expiredAtIssue" { status = 401; break }
                if mode == "legacy" { status = 404; break }
                if mode == "limit" { status = 409; break }
                json = #"{"id":"tok_1234abcd","token":"\#(Self.token)","role":"\#(role)"}"#
            case "/api/auth/tokens" where request.httpMethod == "DELETE":
                XCTAssertEqual(auth, "Bearer " + Self.token)
                XCTAssertEqual(url.query, "id=tok_1234abcd")
                // A distinct failure makes the test observe a revocation attempt.
                if mode == "deleteFailed" { status = 503 }
            case "/api/auth/logout":
                XCTAssertEqual(auth, "Bearer temporary")
            case "/api/auth/me": json = #"{"auth_enabled":true,"authenticated":true}"#
            case "/api/status":
                if mode == "resume" { XCTAssertEqual(auth, "Bearer " + Self.token) }
                json = #"{"hub_name":"Living Room","role":"\#(role)"}"#
            case "/api/system-info":
                XCTAssertTrue(admin)
                json = #"{"mem_total_kb":29000}"#
            case "/api/activities" where mode == "control":
                json = #"{"activities":[{"id":"2","name":"Movie","deviceIds":["1"]},{"id":"3","name":"TV","deviceIds":["1"]}]}"#
            case "/api/inventory" where mode == "control":
                json = #"{"devices":[{"id":"1","name":"TV","commands":["Select","Play"]}]}"#
            case "/api/activity" where request.httpMethod == "GET":
                json = #"{"activity":"2","state":2}"#
            case "/api/rf/status": json = #"{"slots":[{"slot":1,"active":true,"has_screen":true}]}"#
            case "/api/rf-mapping": json = #"{"activities":{"2":{"Select":{"deviceId":"1","command":"Play"},"Back":{}}}}"#
            case "/api/plugins": json = #"{"plugins":[{"id":"demo","running":true}]}"#
            case "/api/ir-send", "/api/activity", "/api/poweroff":
                Self.lock.withLock { Self.writes.append(url.path) }
                if url.path == "/api/ir-send" { status = 503 }
            case "/api/activities": json = #"{"activities":[]}"#
            case "/api/inventory": json = #"{"devices":[]}"#
            default: XCTFail("Unexpected route")
            }
        }
        let response = HTTPURLResponse(url: url, statusCode: status, httpVersion: nil, headerFields: nil)!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(json.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }
}

@MainActor
final class SessionTests: XCTestCase {
    private let suite = UUID().uuidString
    private lazy var defaults = UserDefaults(suiteName: suite)!
    private lazy var vault = HubKeychain(service: "HarmonyTV-tests-" + suite)

    func testUnitBoundKeychainAndPortIsolation() async throws {
        let unit = "12345678901234-123456"
        let old = "http://192.0.2.1:8089"
        let current = try XCTUnwrap(URL(string: "http://harmony-ng-\(unit).local:8089"))
        defer {
            try? vault.removeLocal(old)
            try? vault.removeLocal(current.absoluteString)
        }
        try vault.save(HubAccess(token: HubStub.token, id: "tok_1234abcd", unitID: unit), at: old)
        XCTAssertEqual(try vault.read(unitID: unit)?.id, "tok_1234abcd")
        XCTAssertNil(try vault.read(old))
        let wrong = try await vault.candidate(for: URL(string: "http://harmony-ng-\(unit).local:9000")!)
        XCTAssertNil(wrong)
        let moved = try await vault.candidate(for: current)
        XCTAssertEqual(moved?.token, HubStub.token)
        vault.bind(unit, to: current.absoluteString)
        XCTAssertNil(try vault.localAccess(old))
        try vault.removeLocal(current.absoluteString)
        XCTAssertNil(try vault.read(unitID: unit))
    }


    private func session(_ mode: String = "normal") -> Session {
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [HubStub.self]
        config.httpAdditionalHeaders = ["Test-Mode": mode]
        let transport = URLSession(configuration: config)
        return Session(defaults: defaults, keychain: vault) { try HubClient(address: $0, session: transport) }
    }

    private func login(_ mode: String = "normal", remember: Bool = true) async -> Session {
        let app = session(mode)
        await app.connect("living.invalid")
        XCTAssertTrue(app.needsLogin)
        await app.connect(app.address, username: "fixture", password: "dummy", remember: remember)
        XCTAssertNotNil(app.hub)
        return app
    }

    override func tearDown() async throws {
        try await MainActor.run {
            defaults.removePersistentDomain(forName: suite)
            try vault.remove(HubStub.origin)
        }
    }

    func testControlRecoveryAndStaleActions() async throws {
        HubStub.lock.withLock { HubStub.writes = [] }
        let app = await login("control", remember: false)
        await app.pollControl()
        XCTAssertEqual(app.running?.name, "Movie")
        XCTAssertEqual(app.route("Select")?.name, "Play")
        XCTAssertNil(app.route("Back"))
        let sample = try await app.readPlugins()
        XCTAssertEqual(sample.items.first?.name, "demo")
        XCTAssertEqual(sample.items.first?.state, .running)
        await app.perform(.key("Select"), expected: app.current)
        XCTAssertTrue(app.disconnected)
        await app.perform(.key("Select"), expected: app.current)
        await app.pollControl()
        XCTAssertTrue(app.ready)
        await app.perform(.start("3"), expected: app.current)
        await app.perform(.stop, expected: nil)
        XCTAssertEqual(HubStub.lock.withLock { HubStub.writes }, ["/api/ir-send","/api/activity"])
        app.leave()
        XCTAssertNil(app.current)
        XCTAssertNil(app.route("Select"))
    }

    func testRelaunchSwitchAndSignOut() async throws {
        let first = await login()
        XCTAssertNil(first.message)
        XCTAssertEqual(try vault.read(HubStub.origin)?.token, HubStub.token)
        XCTAssertEqual(Set(defaults.persistentDomain(forName: suite)!.keys), ["hubs", "resumeHub"])
        let app = session("resume")
        await app.resumeLastHub()
        XCTAssertEqual(app.hub?.isAdmin, true)
        app.leave()
        await app.resumeLastHub()
        XCTAssertNil(app.hub)
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
        await app.connect(HubStub.origin)
        XCTAssertNotNil(app.hub)
        await app.signOut()
        XCTAssertNil(app.hub)
        XCTAssertNil(app.message)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertTrue(app.saved.contains(HubStub.origin))
        await app.connect(HubStub.origin)
        XCTAssertTrue(app.needsLogin)
    }

    func testRejectedWhileRememberingDoesNotOpenDashboard() async throws {
        let app = session("expiredAtIssue")
        await app.connect(HubStub.origin, username: "fixture", password: "dummy", remember: true)
        XCTAssertTrue(app.needsLogin)
        XCTAssertNil(app.hub)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertEqual(app.message, HubError.unauthorized.localizedDescription)
    }

    func testAdministratorOnlyActionPreservesAccess() async throws {
        let app = await login("operator")
        let api = try XCTUnwrap(app.client)
        app.handle(HubError.http(403), from: api)
        XCTAssertEqual(app.message, HubError.http(403).localizedDescription)
        XCTAssertFalse(app.needsLogin)
        XCTAssertTrue(app.client === api)
        XCTAssertNotNil(try vault.read(HubStub.origin))
    }

    func testOneTimeLogin() async throws {
        let app = await login(remember: false)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
        app.leave()
        await app.connect(HubStub.origin)
        XCTAssertTrue(app.needsLogin)
    }

    func testOpenHubDoesNotCreateAccess() async throws {
        let app = session("open")
        await app.connect(HubStub.origin)
        XCTAssertNotNil(app.hub)
        XCTAssertFalse(app.hasLogin)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
    }

    func testRejectedDuringUseRemovesRememberedAccess() async throws {
        let app = await login()
        let api = try XCTUnwrap(app.client)
        app.handle(HubError.unauthorized, from: api)
        XCTAssertTrue(app.needsLogin)
        XCTAssertNil(app.hub)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
    }

    func testAccessIsBoundToTheExactOrigin() async throws {
        let app = await login("operator")
        XCTAssertEqual(app.hub?.isAdmin, false)
        app.leave()
        for other in ["http://living.invalid:8090", "https://living.invalid:8089", "bedroom.invalid"] {
            await session().connect(other)
        }
        XCTAssertNotNil(try vault.read(HubStub.origin))
    }

    func testOfflinePreservesAccessButRevocationClearsIt() async throws {
        _ = await login()
        let offline = session("offline")
        await offline.resumeLastHub()
        XCTAssertEqual(offline.message, HubError.unavailable)
        XCTAssertFalse(offline.needsLogin)
        XCTAssertNotNil(try vault.read(HubStub.origin))
        let revoked = session("revoked")
        await revoked.resumeLastHub()
        XCTAssertEqual(revoked.message, HubError.unauthorized.localizedDescription)
        XCTAssertTrue(revoked.needsLogin)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
    }

    func testForgetEvenIfRevokeFails() async throws {
        _ = await login()
        let app = session("deleteFailed")
        await app.forget(HubStub.origin)
        XCTAssertTrue(app.saved.isEmpty)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
        XCTAssertTrue(app.message?.contains("Couldn’t confirm") == true)
    }

    func testLegacySessionAndTokenLimit() async throws {
        let legacy = await login("legacy")
        XCTAssertEqual(try vault.read(HubStub.origin)?.token, "temporary")
        XCTAssertNotNil(legacy.message)
        await legacy.signOut()
        let limited = await login("limit")
        XCTAssertNotNil(limited.message)
        XCTAssertNil(try vault.read(HubStub.origin))
        XCTAssertNil(defaults.string(forKey: "resumeHub"))
    }
}
