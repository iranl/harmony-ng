import XCTest

@MainActor final class RemoteTests: XCTestCase {
    private let demo = URL(string: "http://127.0.0.1:18289/test/")!

    private func capture(_ name: String) {
        let image = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        image.name = name
        image.lifetime = .keepAlways
        add(image)
    }

    private func setFixture(_ action: String = "reset") async throws {
        continueAfterFailure = false
        var request = URLRequest(url: demo.appendingPathComponent(action))
        request.httpMethod = "POST"
        let (_, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
    }

    private func launch() async throws -> XCUIApplication {
        try await setFixture()
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture"]
        app.launch()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 12))
        return app
    }

    private func events(waitFor count: Int = 0) async throws -> [[String]] {
        // Only poll the fixture journal. Never repeat a tap to wait for delivery.
        let deadline = ContinuousClock.now.advanced(by: .seconds(1))
        while true {
            let (data, _) = try await URLSession.shared.data(from: demo.appendingPathComponent("events"))
            let sent = try JSONDecoder().decode([[String]].self, from: data)
            if sent.count >= count || ContinuousClock.now >= deadline { return sent }
            try await Task.sleep(for: .milliseconds(50))
        }
    }

    // A full swipe can coast past several rows on watchOS. Hold at the end
    // of a short drag to keep the next group of controls on screen.
    private func scrollHalfScreen(_ app: XCUIApplication) {
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.84))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.34))
        start.press(forDuration: 0.1, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.25)
    }

    private func showActivities(_ app: XCUIApplication) -> Bool {
        let back = app.navigationBars.buttons["BackButton"]
        let activity = app.buttons["Start Watch TV"]
        guard back.waitForExistence(timeout: 6), back.isHittable else { return false }
        back.tap()
        if activity.waitForExistence(timeout: 4) { return true }
        // A cold watchOS simulator can drop its first tap. Only retry navigation
        // if the original remote is still visible. Never replay a Hub command.
        guard app.buttons["key-Select"].exists, back.exists, back.isHittable else { return false }
        back.tap()
        return activity.waitForExistence(timeout: 6)
    }

    func testAddFirstHub() async throws {
        try await setFixture()
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture", "-emptyFixture"]
        app.launch()
        let field = app.textFields.firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 8))
        capture("Connect")
        XCTAssertFalse(app.buttons["Connect"].isEnabled)
        field.tap()
        app.typeText("127.0.0.1:18289")
        if app.buttons["Done"].exists { app.buttons["Done"].tap() }
        let connect = app.buttons["Connect"]
        XCTAssertTrue(connect.waitForExistence(timeout: 6))
        XCTAssertTrue(connect.isEnabled)
        capture("Address")
        app.buttons["Check address"].tap()
        let summary = app.staticTexts.containing(NSPredicate(format: "label CONTAINS '64 MB RAM'")).firstMatch
        XCTAssertTrue(summary.waitForExistence(timeout: 6))
        XCTAssertFalse(app.buttons["key-Select"].exists)
        capture("AddressCheck")
        XCTAssertLessThanOrEqual(summary.frame.maxY, app.frame.maxY)
        XCTAssertTrue(connect.isHittable)
        connect.tap()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 10))
    }

    func testHubIDPreview() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture", "-emptyFixture"]
        app.launch()
        let byID = app.switches["Use Hub ID"]
        XCTAssertTrue(byID.waitForExistence(timeout: 10))
        byID.tap()
        app.textFields["Hub ID"].tap()
        app.typeText("studio")
        if app.buttons["Done"].exists { app.buttons["Done"].tap() }
        XCTAssertTrue(app.staticTexts["harmony-ng-studio.local"].waitForExistence(timeout: 4))
        let connect = app.buttons["Connect"]
        XCTAssertTrue(connect.isEnabled)
        capture("HubID")
        XCTAssertLessThanOrEqual(connect.frame.maxY, app.frame.maxY)
    }

    func testLargerTextRemote() async throws {
        try await setFixture()
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture",
                               "-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryXXXL"]
        app.launch()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 10))
        var frames: [CGRect] = []
        for key in ["Select", "DirectionUp", "DirectionDown", "DirectionLeft", "DirectionRight",
                    "Back", "Home", "Menu", "VolumeMute"] {
            let button = app.buttons["key-" + key]
            XCTAssertTrue(button.isHittable)
            let frame = button.frame
            XCTAssertGreaterThanOrEqual(min(frame.width, frame.height), 32, key)
            // Allow fractional point rounding when XCTest reports adjacent frames.
            XCTAssertFalse(frames.contains { $0.intersects(frame.insetBy(dx: 1, dy: 1)) }, key)
            frames.append(frame)
        }
        capture("LargeNavigation")
        guard showActivities(app) else { return XCTFail("Could not open Activities with larger text") }
        capture("LargeActivities")
    }

    func testRingAndCornerShortcuts() async throws {
        let app = try await launch()
        for key in ["Back", "DirectionUp", "Home", "DirectionLeft", "Select", "DirectionRight",
                    "Menu", "DirectionDown", "VolumeMute"] {
            app.buttons["key-" + key].tap()
        }
        let expected = ["Back", "Up", "Home", "Left", "Select", "Right", "Menu", "Down"].map { ["player", $0] }
        let sent = try await events(waitFor: expected.count + 1)
        XCTAssertEqual(sent, expected + [["sound", "Mute"]])
    }

    func testNavigationVolumePlaybackAndCommands() async throws {
        let app = try await launch()
        capture("Navigation")
        app.buttons["key-Select"].tap()
        XCUIDevice.shared.rotateDigitalCrown(delta: 0.4)
        try await Task.sleep(for: .milliseconds(750))
        let first = try await events()
        XCTAssertEqual(first.first, ["player", "Select"])
        XCTAssertTrue(first.contains(["sound", "VolumeUp"]), "\(first)")
        app.swipeLeft()
        XCTAssertTrue(app.buttons["key-PlayPause"].waitForExistence(timeout: 4))
        XCTAssertFalse(app.buttons["key-ChannelUp"].exists)
        capture("Playback")
        app.buttons["key-PlayPause"].tap()
        app.buttons["key-VolumeDown"].tap()
        app.swipeLeft()
        let commands = app.buttons["All commands"]
        XCTAssertTrue(commands.waitForExistence(timeout: 4))
        capture("More")
        let before = try await events()
        XCUIDevice.shared.rotateDigitalCrown(delta: -0.3)
        let after = try await events()
        XCTAssertEqual(before, after, "The Crown must not send commands on More.")
        commands.tap()
        XCTAssertTrue(app.buttons["Up"].waitForExistence(timeout: 4))
        capture("Commands")
        app.buttons["Up"].tap()
        try await Task.sleep(for: .milliseconds(300))
        let sent = try await events()
        XCTAssertEqual(Array(sent.suffix(3)), [["player", "PlayPause"], ["sound", "VolumeDown"], ["player", "Up"]])
    }

    func testOfflineRetryDoesNotReplayInput() async throws {
        let app = try await launch()
        app.buttons["key-Select"].tap()
        let initial = try await events(waitFor: 1)
        XCTAssertEqual(initial, [["player", "Select"]])
        try await setFixture("offline")
        let retry = app.buttons["Retry Hub"]
        XCTAssertTrue(retry.waitForExistence(timeout: 9))
        XCTAssertFalse(app.buttons["key-Select"].exists)
        capture("Offline")
        XCUIDevice.shared.rotateDigitalCrown(delta: 0.3)
        try await setFixture("online")
        retry.tap()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 6))
        let sent = try await events()
        XCTAssertEqual(sent, initial)
    }

    func testHandsetDetails() async throws {
        try await setFixture()
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture", "-home"]
        app.launch()
        let status = app.navigationBars.buttons.matching(identifier: "hub-connection").firstMatch
        XCTAssertTrue(status.waitForExistence(timeout: 10))
        XCTAssertTrue(status.label.contains("Connected"))
        let remotes = app.buttons["Remotes"]
        for _ in 0..<3 where !remotes.isHittable { app.swipeUp() }
        remotes.tap()
        let rows = app.descendants(matching: .any)
        let low = rows["handset-3"]
        XCTAssertTrue(low.waitForExistence(timeout: 5))
        XCTAssertTrue(low.label.contains("Low battery, 12 percent"), low.label)
        XCTAssertTrue(low.label.contains("Last seen 8 min ago"), low.label)
        XCTAssertTrue(rows["handset-1"].label.contains("86 percent"))
        capture("Remotes")
        scrollHalfScreen(app)
        XCTAssertTrue(rows["handset-2"].label.contains("Battery unknown"))
        scrollHalfScreen(app)
        capture("Bluetooth")
    }

    func testPluginStatusFromHub() async throws {
        try await setFixture()
        let app = XCUIApplication()
        app.launchArguments = ["-fixture", "-resetFixture", "-home"]
        app.launch()
        let status = app.navigationBars.buttons.matching(identifier: "hub-connection").firstMatch
        XCTAssertTrue(status.waitForExistence(timeout: 10))
        status.tap()
        let link = app.buttons["Plugin status"]
        for _ in 0..<4 where !link.isHittable { scrollHalfScreen(app) }
        XCTAssertTrue(link.isHittable)
        link.tap()
        let rows = app.descendants(matching: .any)
        XCTAssertTrue(rows["plugin-ram"].waitForExistence(timeout: 6))
        XCTAssertTrue(rows["plugin-ram"].label.contains("11.0 MB"))
        XCTAssertTrue(rows["plugin-storage"].label.contains("3.5 MB"))
        capture("Plugin resources")
        let bridge = rows["plugin-harmony-matter"]
        for _ in 0..<4 where !bridge.isHittable { scrollHalfScreen(app) }
        XCTAssertTrue(bridge.label.contains("Matter bridge"), bridge.label)
        XCTAssertTrue(bridge.label.contains("Running"), bridge.label)
        scrollHalfScreen(app)
        capture("Device plugins")
        let input = rows["plugin-ps3-bd-remote"]
        for _ in 0..<4 where !input.isHittable { scrollHalfScreen(app) }
        XCTAssertTrue(input.label.contains("Disabled"), input.label)
        scrollHalfScreen(app)
        capture("Remote inputs")
    }

    func testProtectedHubForm() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-loginFixture", "-resetFixture"]
        app.launch()
        let recent = app.buttons.containing(NSPredicate(format: "label CONTAINS 'Living Room'")).firstMatch
        XCTAssertTrue(recent.waitForExistence(timeout: 10))
        capture("Hubs")
        app.buttons["Check saved Hubs"].tap()
        let result = app.buttons.containing(NSPredicate(format: "label CONTAINS 'Sign-in required'")).firstMatch
        XCTAssertTrue(result.waitForExistence(timeout: 6))
        capture("Checked")
        recent.tap()
        XCTAssertTrue(app.buttons["AutoFill"].waitForExistence(timeout: 6))
        XCTAssertTrue(app.staticTexts["http://127.0.0.1:18290"].exists)
        capture("SignIn")
        scrollHalfScreen(app)
        XCTAssertTrue(app.secureTextFields.firstMatch.waitForExistence(timeout: 5))
        capture("Account")
        XCTAssertFalse(app.buttons["Sign in once"].isEnabled)
        let changeHub = app.buttons["Change Hub"]
        for _ in 0..<3 where !changeHub.isHittable { app.swipeUp() }
        changeHub.tap()
        XCTAssertTrue(recent.waitForExistence(timeout: 4))
    }

    func testManualSignInRelaunchAndSignOut() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-loginFixture", "-resetFixture"]
        app.launch()
        let recent = app.buttons.containing(NSPredicate(format: "label CONTAINS 'Living Room'")).firstMatch
        XCTAssertTrue(recent.waitForExistence(timeout: 10))
        recent.tap()
        XCTAssertTrue(app.buttons["AutoFill"].waitForExistence(timeout: 6))
        app.swipeUp()
        let password = app.secureTextFields.firstMatch
        XCTAssertTrue(password.waitForExistence(timeout: 4))
        password.tap()
        app.typeText("demo")
        if app.buttons["Done"].exists { app.buttons["Done"].tap() }
        let remember = app.buttons["Sign in & remember"]
        XCTAssertTrue(remember.waitForExistence(timeout: 6))
        XCTAssertTrue(remember.isEnabled)
        remember.tap()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 8))
        app.terminate()
        app.launchArguments = ["-loginFixture"]
        app.launch()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 10))
        guard showActivities(app) else { return XCTFail("Could not return to Activities after relaunch") }
        let settings = app.buttons["hub-settings"]
        for _ in 0..<3 where !settings.isHittable { app.swipeUp() }
        XCTAssertTrue(settings.isHittable)
        settings.tap()
        XCTAssertTrue(app.staticTexts["64 MB RAM"].waitForExistence(timeout: 5))
        capture("Hub")
        let signOut = app.buttons["Sign out"]
        if !signOut.isHittable { app.swipeUp() }
        XCTAssertTrue(signOut.waitForExistence(timeout: 4))
        signOut.tap()
        // The settings list behind the confirmation also has a Sign out cell.
        app.tables.cells["Sign out"].tap()
        XCTAssertTrue(recent.waitForExistence(timeout: 6))
        recent.tap()
        XCTAssertTrue(app.buttons["AutoFill"].waitForExistence(timeout: 6))
    }

    func testForgetHub() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-loginFixture", "-resetFixture"]
        app.launch()
        let recent = app.buttons.containing(NSPredicate(format: "label CONTAINS 'Living Room'")).firstMatch
        XCTAssertTrue(recent.waitForExistence(timeout: 10))
        recent.swipeLeft()
        app.buttons["Forget"].tap()
        app.cells["Forget Hub"].tap()
        XCTAssertTrue(app.textFields.firstMatch.waitForExistence(timeout: 6))
        XCTAssertFalse(recent.exists)
    }

    func testActivityAndPower() async throws {
        let app = try await launch()
        guard showActivities(app) else { return XCTFail("Could not return to Activities from the remote") }
        let start = app.buttons["Start Watch TV"]
        capture("Activities")
        start.tap()
        XCTAssertTrue(app.buttons["key-Select"].waitForExistence(timeout: 8))
        app.buttons["key-Select"].tap()
        app.swipeLeft()
        XCTAssertTrue(app.buttons["key-ChannelUp"].waitForExistence(timeout: 4))
        capture("Channels")
        app.swipeLeft()
        let off = app.buttons["Power off"]
        XCTAssertTrue(off.waitForExistence(timeout: 5))
        off.tap()
        XCTAssertTrue(app.staticTexts["Stop Watch TV?"].waitForExistence(timeout: 4))
        capture("Power")
        app.cells["Power off"].tap()
        XCTAssertTrue(start.waitForExistence(timeout: 8))
        app.swipeUp()
        let devices = app.buttons["Devices"]
        if !devices.isHittable { app.swipeUp() }
        XCTAssertTrue(devices.waitForExistence(timeout: 4))
        devices.tap()
        let sound = app.buttons.containing(NSPredicate(format: "label CONTAINS 'Soundbar'")).firstMatch
        XCTAssertTrue(sound.waitForExistence(timeout: 4))
        sound.tap()
        XCTAssertTrue(app.buttons["key-VolumeUp"].waitForExistence(timeout: 4))
        XCTAssertTrue(app.buttons["key-Stop"].isHittable)
        XCTAssertFalse(app.buttons["key-Rewind"].exists)
        capture("Soundbar")
        app.buttons["key-VolumeUp"].tap()
        try await Task.sleep(for: .milliseconds(300))
        let sent = try await events()
        XCTAssertEqual(sent, [["tv", "Select"], ["sound", "VolumeUp"]])
    }

    func testSleepTimer() async throws {
        let app = try await launch()
        app.swipeLeft()
        app.swipeLeft()
        let timer = app.buttons["Sleep timer"]
        XCTAssertTrue(timer.waitForExistence(timeout: 4))
        timer.tap()
        let duration = app.buttons["30 min"]
        XCTAssertTrue(duration.waitForExistence(timeout: 4))
        duration.tap()
        let cancel = app.buttons["Cancel timer"]
        XCTAssertTrue(cancel.waitForExistence(timeout: 4))
        capture("Timer")
        cancel.tap()
        XCTAssertTrue(cancel.waitForNonExistence(timeout: 4))
        XCTAssertTrue(duration.exists)
    }
}
