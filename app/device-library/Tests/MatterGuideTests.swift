#if os(macOS)
import XCTest
@testable import DeviceLibrary

final class MatterGuideTests: XCTestCase {
  private final class Fixture {
    var id = "unit-a"
    var admin = true
    var enabled = true
    var version = "1.0"
    var changes: [String] = []
    var dropReply = false
    var running = true
    var restartConfirmed = true

    func request(_ route: String, _ body: Data?) async throws -> Data {
      switch (route, body) {
      case ("plugins", nil):
        return try JSONSerialization.data(withJSONObject: ["plugins": [
          ["id": "harmony-matter", "enabled": enabled, "version": version, "running": running]
        ]])
      case ("status", nil):
        return try JSONSerialization.data(withJSONObject: [
          "role": admin ? "admin" : "user", "auth_enabled": true, "hub_id": id
        ])
      case ("plugins/action", let data?):
        XCTAssertEqual(try JSONSerialization.jsonObject(with: data) as? [String: String],
                       ["id": "harmony-matter", "action": "restart"])
        changes.append(route)
        if dropReply { throw URLError(.timedOut) }
        running = restartConfirmed
        return Data(#"{"ok":true}"#.utf8)
      default:
        XCTFail("Unexpected request")
        throw URLError(.badURL)
      }
    }
  }

  func testManualAndLocalDecoding() throws {
    let plain = try XCTUnwrap(HomeCode.decode("3497-011-2332"))
    XCTAssertEqual(plain.manual, "3497-011-2332")
    XCTAssertNil(plain.qr)
    for text in ["", "MT:", "0123456789", "abcdefghijk", "MT:Y.K9042C00KA0648G00*MT:B", String(repeating:"9",count:300)] {
      XCTAssertNil(HomeCode.decode(text))
    }
    if #available(macOS 14.6, *) {
      let decoded = try XCTUnwrap(HomeCode.decode("MT:Y.K9042C00KA0648G00"))
      XCTAssertEqual(decoded.manual, plain.manual)
      XCTAssertNotNil(decoded.image)
    }
  }

  func testRestartRequiresOriginalRunningPluginAndAdmin() async throws {
    let fixture = Fixture()
    let original = try await BridgeCheck.read(fixture.request)
    XCTAssertTrue(fixture.changes.isEmpty)
    for change in 0...4 {
      let f = Fixture()
      switch change {
      case 0: f.admin = false
      case 1: f.enabled = false
      case 2: f.version = "2.0"
      case 3: f.id = "other"
      default: f.running = false
      }
      do { try await original.restart(f.request); XCTFail("Restart must stop on stale inventory") }
      catch { XCTAssertTrue(f.changes.isEmpty) }
    }
    try await original.restart(fixture.request)
    XCTAssertEqual(fixture.changes, ["plugins/action"])
  }

  func testInterruptedOrStoppedNeverClaimsSuccessOrRetries() async throws {
    for lost in [true, false] {
      let f = Fixture()
      f.dropReply = lost
      f.restartConfirmed = false
      let original = try await BridgeCheck.read(f.request)
      do { try await original.restart(f.request); XCTFail("Readback required") }
      catch { XCTAssertEqual(f.changes, ["plugins/action"]) }
    }
  }
}
#endif
