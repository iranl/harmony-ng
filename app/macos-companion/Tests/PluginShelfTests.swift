#if HNG_INPUT
import Foundation
import Testing
@testable import HarmonyMac

/// Exercise the native C boundary with the same snapshots used by the sheet.
@MainActor @Test func smartHomeIsSeparateFromInputsAndDevicePlugins() throws {
  let inventory: [String: Any] = [
    "platform": "v4", "ipv6_available": true,
    "plugins": [
      ["id":"harmony-matter", "name":"Bridge", "version":"0.3.1", "enabled":true,
       "running":true, "manifest":["fork_source":true]],
      ["id":"ps3-bd-remote", "name":"Blu-ray", "version":"1.0.0", "enabled":true, "running":true]
    ]
  ]
  let wire = try JSONSerialization.data(withJSONObject: ["catalog":["hub":inventory]])
  let response = try renderInput(wire)
  typealias Row = [String:Any]
  let root = try #require(try JSONSerialization.jsonObject(with: response) as? Row)
  let bridge = try #require(root["bridge"] as? Row)
  let rows = try #require(root["rows"] as? [Row])
  #expect(bridge["id"] as? String == "harmony-matter")
  #expect(bridge["setupReady"] as? Bool == true)
  #expect(!rows.contains { $0["id"] as? String == "harmony-matter" })
  #expect(rows.contains { $0["id"] as? String == "ps3-bd-remote" && $0["input"] as? Bool == true })
  #expect(rows.contains { $0["id"] as? String == "apple-tv" && $0["input"] as? Bool == false })
}
#endif
