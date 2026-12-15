import XCTest
@testable import AppleHubKit

final class ParityTests: XCTestCase {
    func testCredentialSiteIsNeverAHub() {
        for address in ["https://passwords.example.org/", "PASSWORDS.example.org.:8089",
                        "http://%70asswords.example.org"] {
            XCTAssertThrowsError(try HubClient(address: address, credentialSite: URL(string: "https://passwords.example.org/")!))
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
