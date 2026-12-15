import XCTest
@testable import AppleHubKit

final class ParityTests: XCTestCase {
    func testCredentialSiteIsNeverAHub() {
        for address in ["https://harmony-ng.downwithmusk.ca/", "HARMONY-NG.downwithmusk.ca.:8089",
                        "http://%68armony-ng.downwithmusk.ca"] {
            XCTAssertThrowsError(try HubClient(address: address))
        }
    }

    func testCombinedRoutesAndActivityOnlyBindings() throws {
        let row = ["name":"Play", "id":"one", "transport":"plugin", "plugin":"player"]
        let single = try XCTUnwrap(Device(["id":"d","commands":[row]]))
        let combined = try XCTUnwrap(Device(["id":"d","commands":[row, ["name":"Play","id":"two"]]]))
        let map = RemoteMapping(["activities":["-1":["Play":["action":"activity_stop"]]]])
        XCTAssertEqual(map.assignment("Play", activityID:"2", devices:[single], activities:[]), "Stop activity")
        XCTAssertNil(map.command(for:"Play", activityID:"2", devices:[single]))
        XCTAssertNil(map.deviceCommand(for:"Play", device:combined))
        let command = try XCTUnwrap(map.deviceCommand(for:"Play", device:single))
        XCTAssertEqual(command.commandID, "one")
        XCTAssertEqual(command.plugin, "player")
        XCTAssertEqual(command.transport, "plugin")
    }

    func testPhysicalLabelsRespectBlanksInventoryAndOverrides() throws {
        let lights = try XCTUnwrap(Device(["id":"m", "plugin":"harmony-matter",
            "commands":[["name":"Button1","label":"Reading"],["name":"Button4","label":"Cinema"]]]))
        func value(_ n: Int) -> Object { ["deviceId":"m", "command":"Button\(n)"] }
        let map = RemoteMapping(["activities":[
            "-1":["ps3:red":value(1), "ps3:blue":value(2), "Other":value(1)],
            "2":["ps3:red":value(4)], "3":["ps3:red":[:]]]])
        XCTAssertEqual(map.matterLabels(activityID: nil, devices:[lights], ps3Only:true), ["Red → Reading"])
        XCTAssertEqual(map.matterLabels(activityID:"2", devices:[lights], ps3Only:true), ["Red → Cinema"])
        XCTAssertTrue(map.matterLabels(activityID:"3", devices:[lights], ps3Only:true).isEmpty)
        XCTAssertTrue(map.matterLabels(activityID:"2", devices:[]).isEmpty)
    }
}

extension ParityTests {
    func testPluginUsageIsBoundedAndNeverAssumesAnInstallFits() throws {
        let data: Object = ["mem_total_kb": 28_100, "mem_available_kb": 10_240,
            "storage": ["free_bytes": 0, "total_bytes": 123_000],
            "plugins": [
                ["id": "ps3-bd-remote", "enabled": true, "running": true, "rss_kb": 256, "size_bytes": 1024],
                ["id": "light", "manifest": ["kind": "remote"], "enabled": false, "rss_kb": 55],
                ["id": "remote-play", "enabled": true, "running": false, "rss_kb": 4, "update_pending": true],
                ["id": "old", "running": 1, "size_bytes": -1],
                ["id": "other", "running": true, "compatible": false]
            ] as [Object]]
        let report = try PluginSnapshot(data)
        XCTAssertEqual(report.capacity, ["10.0 MB RAM available", "0 KB storage free"])
        XCTAssertEqual(report.items.map(\.state), [.running, .disabled, .stopped, .unknown, .incompatible])
        XCTAssertEqual(report.items.map(\.isInput), [true, true, false, false, false])
        XCTAssertEqual(report.items[0].usage, "256 KB RAM · 1 KB stored")
        XCTAssertTrue(report.items.dropFirst().allSatisfy { $0.usage.isEmpty })
        XCTAssertTrue(report.items[2].pending)
    }

    func testOldAndInconsistentPluginResponses() throws {
        let report = try PluginSnapshot(["mem_total_kb": 100, "mem_available_kb": 101,
            "storage": ["free_bytes": true, "total_bytes": 100], "plugins": [
                ["id": "legacy", "running": true, "rss_kb": UInt64.max] as Object]])
        XCTAssertEqual(report.items.first?.name, "legacy")
        XCTAssertNil(report.items.first?.ramBytes)
        XCTAssertTrue(report.capacity.isEmpty)
        XCTAssertThrowsError(try PluginSnapshot([:]))
        XCTAssertThrowsError(try PluginSnapshot(["plugins": [["id": "a"], ["id": "a"]]]))
        XCTAssertTrue(try PluginSnapshot(["plugins": []]).items.isEmpty)
    }
}
