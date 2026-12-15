import AppleHubKit
import XCTest
@testable import HarmonyWatch

/// Run Tests/fixture.py first. Use isolated Keychain and preferences per test.
@MainActor final class SessionTests: XCTestCase {
    private let suite = "HarmonyWatch.tests." + UUID().uuidString
    private lazy var defaults = UserDefaults(suiteName: suite)!
    private lazy var vault = HubKeychain(service: suite)
    private let origin = "http://127.0.0.1:18290"

    override func tearDown() async throws {
        try await MainActor.run {
            defaults.removePersistentDomain(forName: suite)
            try vault.remove(origin)
        }
    }

    private func session(_ mode: String = "normal") -> WatchSession {
        let config = URLSessionConfiguration.ephemeral
        config.httpAdditionalHeaders = ["Test-Mode": mode]
        return WatchSession(access: HubAccessStore(defaults: defaults, service: suite,
                                                  transport: URLSession(configuration: config)))
    }

    private func login(_ mode: String = "normal", remember: Bool = true) async -> WatchSession {
        let model = session(mode)
        await model.connect(origin)
        XCTAssertTrue(model.needsLogin)
        var login = HubLogin()
        login.fill(username: mode == "operator" ? "alex" : "admin", password: "demo")
        await model.connect(origin, login: login, remember: remember)
        XCTAssertEqual(model.hub?.name, "Living Room")
        XCTAssertFalse(model.needsLogin)
        return model
    }

    func testPluginSnapshotOnlyForSelectedAdministrator() async throws {
        let model = await login(remember: false)
        let sample = try await model.readPlugins()
        XCTAssertEqual(sample.ramAvailable, 11 * 1_048_576)
        XCTAssertEqual(sample.items.map(\.isInput), [false, true])
        model.leave()
        do { _ = try await model.readPlugins(); XCTFail("Signed out") }
        catch { XCTAssertEqual(error as? HubError, .http(403)) }
        let restricted = await login("operator", remember: false)
        do { _ = try await restricted.readPlugins(); XCTFail("Administrator required") }
        catch { XCTAssertEqual(error as? HubError, .http(403)) }
    }

    func testAddressAndPasswordManagerSeparation() throws {
        let store = session().access
        XCTAssertEqual(try store.client(for: "hub.local").origin.absoluteString, "http://hub.local:8089")
        for address in [hubPasswordSite, "HARMONY-NG.DOWNWITHMUSK.CA.:8089", "https://harmony-ng%2edownwithmusk.ca",
                        "https://user:secret@other.local",
                        "http://hub.local:8089/api", "http://hub.local?q", "ftp://hub.local"] {
            XCTAssertThrowsError(try store.client(for: address))
        }
    }

    func testRejectedWhileRememberingDoesNotOpenDashboard() async throws {
        let model = session("expiredAtIssue")
        await model.connect(origin)
        var form = HubLogin()
        form.fill(username: "admin", password: "demo")
        await model.connect(origin, login: form, remember: true)
        XCTAssertTrue(model.needsLogin)
        XCTAssertNil(model.hub)
        XCTAssertNil(try vault.read(origin))
        XCTAssertEqual(model.message, HubError.unauthorized.localizedDescription)
    }

    func testIncorrectLoginAndStaleSubmission() async throws {
        let model = session()
        await model.connect(origin)
        var form = HubLogin()
        form.fill(username: "admin", password: "wrong")
        await model.connect(origin, login: form, remember: true)
        XCTAssertNotNil(model.message)
        XCTAssertTrue(model.needsLogin)
        XCTAssertNil(try vault.read(origin))
        model.leave()
        await model.connect("localhost:18290")
        form.password = "demo"
        await model.connect(origin, login: form, remember: true)
        XCTAssertEqual(model.origin, "http://localhost:18290")
        XCTAssertNil(model.hub)
        XCTAssertTrue(model.needsLogin)
    }

    func testLoginRefusesCrossOriginRedirect() async throws {
        let model = session("redirect")
        await model.connect(origin)
        var form = HubLogin()
        form.fill(username: "admin", password: "demo")
        await model.connect(origin, login: form, remember: true)
        XCTAssertEqual(model.message, HubError.http(307).localizedDescription)
        XCTAssertTrue(model.needsLogin)
        XCTAssertNil(model.hub)
        XCTAssertNil(try vault.read(origin))
    }

    func testRememberRelaunchSwitchAndSignOut() async throws {
        let model = await login()
        XCTAssertNil(model.message)
        XCTAssertTrue(model.remembered)
        let saved = try XCTUnwrap(vault.read(origin))
        XCTAssertEqual(saved.id, "tok_1234abcd")
        XCTAssertEqual(Set((defaults.persistentDomain(forName: suite) ?? [:]).keys), ["hubs", "names", "lastHub"])
        let next = session("resume")
        await next.resume()
        XCTAssertTrue(next.ready)
        next.leave()
        await next.resume()
        XCTAssertNil(next.hub)
        XCTAssertNil(next.access.last)
        await next.connect(origin)
        await next.remove(origin, forget: false)
        XCTAssertNil(next.message)
        XCTAssertNil(try vault.read(origin))
        let signedOut = try next.access.client(for: origin)
        await signedOut.resumeSession(token: saved.token)
        do {
            _ = try await signedOut.status()
            XCTFail("The Hub still accepted a signed-out device token.")
        } catch {
            XCTAssertEqual(error as? HubError, .unauthorized)
        }
        XCTAssertNil(next.hub)
        XCTAssertEqual(next.recent, [origin])
        await next.connect(origin)
        XCTAssertTrue(next.needsLogin)
    }

    func testSignInOnceAndOpenHub() async throws {
        let model = await login(remember: false)
        XCTAssertNil(try vault.read(origin))
        XCTAssertNil(model.access.last)
        model.leave()
        let open = session("open")
        await open.connect(origin)
        XCTAssertFalse(open.signedIn)
        XCTAssertEqual(open.access.last, origin)
        XCTAssertNil(try vault.read(origin))
    }

    func testOperatorAndExactOrigin() async throws {
        let model = await login("operator")
        XCTAssertEqual(model.hub?.isAdmin, false)
        XCTAssertEqual(model.command("Select", on: .activity("2"))?.name, "Select")
        model.leave()
        for other in ["http://127.0.0.1:18289", "localhost:18290"] {
            let second = session("other")
            await second.connect(other)
            XCTAssertTrue(second.needsLogin)
        }
        XCTAssertNotNil(try vault.read(origin))
        XCTAssertNil(try vault.read("https://127.0.0.1:18290"))
    }

    func testNetworkFailurePreservesAccessButRevocationClearsIt() async throws {
        _ = await login()
        let offline = session("offline")
        await offline.resume()
        XCTAssertNotNil(offline.message)
        XCTAssertEqual(offline.message, HubError.unavailable)
        XCTAssertFalse(offline.needsLogin)
        XCTAssertNotNil(try vault.read(origin))
        let revoked = session("revoked")
        await revoked.resume()
        XCTAssertEqual(revoked.message, HubError.unauthorized.localizedDescription)
        XCTAssertTrue(revoked.needsLogin)
        XCTAssertNil(try vault.read(origin))
        XCTAssertNil(revoked.access.last)
    }

    func testOutageDisablesKeysAndRecoversWithoutReplayingThem() async throws {
        let model = await login("outage")
        let target = RemoteTarget.activity("2")
        model.tap("Select", on: target)
        model.setActive(false)
        model.setActive(true)
        await model.poll()
        XCTAssertTrue(model.offline)
        XCTAssertFalse(model.ready)
        model.tap("Select", on: target)
        await model.poll()
        XCTAssertTrue(model.ready)
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertTrue(model.ready)
        XCTAssertNotNil(try vault.read(origin))
        // The fixture revokes access if it receives Select, even after a retry.
        model.tap("Select", on: target)
        for _ in 0..<50 where model.hub != nil { try await Task.sleep(for: .milliseconds(20)) }
        XCTAssertTrue(model.needsLogin)
    }

    func testForgetWhenRemoteDeletionFails() async throws {
        _ = await login()
        let model = session("deleteFailed")
        await model.remove(origin, forget: true)
        XCTAssertTrue(model.recent.isEmpty)
        XCTAssertNil(model.access.last)
        XCTAssertNil(try vault.read(origin))
        XCTAssertNotNil(model.message)
    }

    func testOlderFirmwareAndTokenLimit() async throws {
        let legacy = await login("legacy")
        XCTAssertTrue(legacy.remembered)
        XCTAssertNil(try vault.read(origin)?.id)
        XCTAssertTrue(try vault.read(origin)?.token == "fixture")
        XCTAssertNotNil(legacy.message)
        await legacy.remove(origin, forget: true)
        let full = await login("full")
        XCTAssertTrue(full.signedIn)
        XCTAssertFalse(full.remembered)
        XCTAssertNil(try vault.read(origin))
        XCTAssertNotNil(full.message)
    }

    func testKnownHubLookupNeverUsesSavedGrant() async {
        XCTAssertEqual(HubLookup.host("demo-123"), "harmony-ng-demo-123.local")
        XCTAssertNil(HubLookup.host("not.an.id"))
        XCTAssertNil(HubLookup.host("unknown"))
        let model = await login()
        let locked = await HubLookup.check(origin)
        XCTAssertEqual(locked, "Reachable · Sign-in required")
        let open = await HubLookup.check("127.0.0.1:18289")
        XCTAssertTrue(open.contains("64 MB RAM"))
        await model.remove(origin, forget: true)
    }

    func testHandsetScope() async {
        let model = await login(remember: false)
        XCTAssertEqual(model.hub?.firmware, "4.0.3")
        XCTAssertEqual(model.bluetooth?.paired, true)
        XCTAssertEqual(model.bluetooth?.connected, true)
        XCTAssertEqual(model.bluetooth?.hasHandset, true)
        XCTAssertEqual(model.bluetooth?.handsetConnected, false)
        XCTAssertEqual(model.bluetooth?.scopedMapping, true)
        XCTAssertEqual(model.handsets.map(\.battery), [12, 86, nil])
        XCTAssertEqual(model.handsets.map(\.linkSummary), ["Last seen 8 min ago", "Seen recently", "Link unknown"])
        model.leave()
        XCTAssertNil(model.bluetooth)
        XCTAssertTrue(model.handsets.isEmpty)
    }

    func testMappingAndWake() async {
        let model = await login(remember: false)
        let target = RemoteTarget.activity("2")
        XCTAssertNil(model.command("Back", on: target))
        XCTAssertEqual(model.command("VolumeUp", on: target)?.deviceID, "sound")
        XCTAssertEqual(model.command("DirectionUp", on: .device("player"))?.name, "Select")
        XCTAssertNil(model.command("Play", on: .device("5")))
        XCTAssertNil(model.command("Select", on: .activity("4")))
        model.setActive(false)
        model.tap("Select", on: target)
        model.setActive(true)
        XCTAssertFalse(model.ready)
        await model.poll()
        XCTAssertTrue(model.ready)
        let starting = await login("starting", remember: false)
        XCTAssertFalse(starting.ready)
        await starting.choose(nil)
        starting.tap("Select", on: target)
    }

    func testPlaybackUsesOnlyResolvedCommands() {
        func rows(_ commands: String...) -> [[Playback]] {
            Playback.rows(available: commands.contains)
        }
        XCTAssertEqual(rows("Menu", "Home"), [])
        XCTAssertEqual(rows("VolumeUp"), [[.louder]])
        XCTAssertEqual(rows("Play", "Pause", "Stop", "VolumeDown", "VolumeMute", "VolumeUp"),
                       [[.play, .pause, .stop], [.quieter, .mute, .louder]])
        XCTAssertEqual(rows("PlayPause", "Play", "Pause", "Stop", "Rewind", "FastForward"),
                       [[.rewind, .playPause, .forward], [.stop]])
        XCTAssertEqual(rows("PlayPause", "Pause"), [[.playPause, .pause]])
        XCTAssertEqual(rows("Play", "Pause", "Stop", "Rewind", "ChannelDown", "ChannelUp"),
                       [[.rewind, .play], [.previousChannel, .pause, .stop, .nextChannel]])
    }

    func testMappedCommandKeepsTransportAndHandlesRevocation() async throws {
        let model = await login("send")
        model.tap("Select", on: .activity("2"))
        for _ in 0..<50 where model.hub != nil { try await Task.sleep(for: .milliseconds(20)) }
        XCTAssertTrue(model.needsLogin)
        XCTAssertNil(model.hub)
        XCTAssertNil(try vault.read(origin))
    }

    func testDirectCommandKeepsTransport() async throws {
        let model = await login("send", remember: false)
        let entry = try XCTUnwrap(model.devices.first { $0.id == "player" }?.catalog.last)
        model.tap(entry, deviceID: "player", on: .device("player"))
        for _ in 0..<50 where model.hub != nil { try await Task.sleep(for: .milliseconds(20)) }
        XCTAssertTrue(model.needsLogin)
    }

    func testSleepTimerIsBoundToTheRunningActivity() async {
        let model = await login("operator", remember: false)
        let different = await model.sleepTimer(for: "1", minutes: 15)
        XCTAssertEqual(different, .failed)
        let set = await model.sleepTimer(for: "2", minutes: 30)
        guard case .running(let end) = set else { return XCTFail("Timer was not started") }
        XCTAssertEqual(end.timeIntervalSinceNow, 1800, accuracy: 3)
        let cancelled = await model.sleepTimer(for: "2", minutes: 0)
        XCTAssertEqual(cancelled, .off)
        let changed = await login("changed", remember: false)
        let stale = await changed.sleepTimer(for: "2", minutes: 15)
        XCTAssertEqual(stale, .failed)
        let legacy = await login("legacy", remember: false)
        let unsupported = await legacy.sleepTimer(for: "2")
        XCTAssertEqual(unsupported, .unsupported)
        XCTAssertTrue(legacy.ready)
    }
}
