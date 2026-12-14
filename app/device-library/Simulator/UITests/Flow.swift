import XCTest

// Opt-in live archive smoke test. Run with a fresh loopback fixture only.
final class Flow: XCTestCase {
  let app = XCUIApplication(bundleIdentifier: "com.harmony.hubcontrol.gpui")
  func snap(_ name: String) {
    let a = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
    a.name = name
    a.lifetime = .keepAlways
    add(a)
  }
  func click(_ label: String) {
    let b = app.buttons.matching(NSPredicate(format: "label BEGINSWITH %@", label)).firstMatch
    guard b.waitForExistence(timeout: 24) else {
      snap("missing")
      XCTFail(label)
      return
    }
    b.tap()
  }
  func search(_ q: String) {
    let t = app.textFields.firstMatch
    XCTAssert(t.waitForExistence(timeout: 24))
    t.tap()
    t.typeText(q + "\n")
    sleep(1)
  }
  func testFlow() {
    continueAfterFailure = false
    app.launchEnvironment = ["HNG_LIBRARY_PREVIEW": "1"]
    app.launch()
    sleep(2)
    snap("home")
    click("ReadyWare")
    snap("finder")
    click("Back")
    click("Harmony IR Archive")
    search("Sony")
    click("Sony")
    search("CDP222ES")
    snap("models")
    click("CDP222ES")
    XCTAssert(app.staticTexts["Review commands"].waitForExistence(timeout: 24))
    snap("commands")
    click("Activities")
    snap("activities")
    click("Movie night")
    click("Review changes")
    snap("review")
    click("Add to Hub")
    XCTAssert(app.staticTexts["Saved to Hub"].waitForExistence(timeout: 10))
    snap("success")
    click("Done")
    app.terminate()
    app.launch()
    sleep(2)
    app.swipeUp()
    click("Check for new buttons")
    click("Sony CDP222ES")
    snap("update")
    click("Check Harmony archive")
    click("CDP222ES")
    XCTAssert(app.staticTexts["Review commands"].waitForExistence(timeout: 24))
    snap("compare")
    XCTAssert(app.staticTexts["This device already has every button in the profile."].exists)
    click("Cancel")
    app.terminate()
    app.launch()
    sleep(2)
    click("Manage activities")
    click("Sony CDP222ES")
    click("Movie night")
    click("Review changes")
    snap("remove")
    click("Save changes")
    XCTAssert(app.staticTexts["Saved to Hub"].waitForExistence(timeout: 10))
  }
}

// Offline. Uses the real GPUI sheet, simulator-only catalog and the loopback Hub.
extension Flow {
  func testReadyWareFileFallback() {
    continueAfterFailure = false
    app.launchEnvironment = ["HNG_LIBRARY_PREVIEW": "1"]
    app.launch()
    click("ReadyWare")
    XCTAssertTrue(app.buttons["Import JSON"].waitForExistence(timeout: 5))
    XCTAssertFalse(app.buttons["Search remotes"].exists)
    click("How to export")
    XCTAssertTrue(
      app.staticTexts["1. Choose a remote in Finder and open its builder."].waitForExistence(
        timeout: 5))
    click("Back")
    XCTAssertTrue(app.staticTexts["Device library"].waitForExistence(timeout: 5))
  }

  func testReadyWare() {
    continueAfterFailure = false
    app.launchEnvironment = ["HNG_LIBRARY_PREVIEW": "readyware"]
    app.launch()
    click("ReadyWare")
    XCTAssertTrue(app.buttons["Import JSON"].waitForExistence(timeout: 5))
    search("missing")
    XCTAssertTrue(app.staticTexts["No matching IR remotes"].waitForExistence(timeout: 5))
    click("Clear search")
    search("offline")
    XCTAssertTrue(
      app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Try again'")).firstMatch
        .waitForExistence(timeout: 5))
    click("Clear search")
    search("CD 20")
    snap("Search")
    click("Aurora CD-20,")
    XCTAssertTrue(app.staticTexts["Review commands"].waitForExistence(timeout: 8))
    click("Back")
    click("Aurora CD-20,")
    click("Clear")
    click("Play")
    click("Pause")
    snap("Select")
    click("Activities")
    click("Listen to music")
    click("Review changes")
    XCTAssertTrue(app.staticTexts["Play · Pause"].waitForExistence(timeout: 5))
    snap("Review")
    click("Add to Hub")
    XCTAssertTrue(app.staticTexts["Saved to Hub"].waitForExistence(timeout: 10))
    click("Done")
    app.terminate()
    app.launch()
    XCTAssertTrue(app.staticTexts["Device library"].waitForExistence(timeout: 10))
    app.swipeUp()
    click("Check for new buttons")
    click("Aurora CD-20")
    click("Check ReadyWare")
    click("Search remotes")
    click("Aurora CD-20,")
    XCTAssertTrue(
      app.staticTexts["Keeping 2 matching buttons. Saved codes always take priority."]
        .waitForExistence(timeout: 5))
    snap("Compare")
    click("Activities")
    click("Review changes")
    XCTAssertTrue(app.staticTexts["Eject"].waitForExistence(timeout: 5))
    click("Save changes")
    XCTAssertTrue(app.staticTexts["Saved to Hub"].waitForExistence(timeout: 10))
  }
}
