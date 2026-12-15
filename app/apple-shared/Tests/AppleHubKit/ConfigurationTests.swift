import Foundation
import Testing
@testable import AppleHubKit

private func activityRow() -> Object {
    ["id": 23, "name": "Movie", "type": "Custom", "icon": "movie.png", "order": 3,
     "deviceIds": [3, "5"], "startSequence": [["type": "Command", "deviceId": "3",
     "command": "Play", "hold": 700, "delay": 100, "extra": ["foo": 1]] as Object],
     "stopSequence": [["type": "Switched"]]]
}

@Test func preserveSequencesAndMetadata() throws {
    var latest = activityRow()
    let original = try #require(Activity(latest))
    var draft = try #require(original.settings)
    draft.name = "Cinema"
    draft.order = 6
    draft.deviceIDs.append("10")
    latest["icon"] = "new.png"
    let result = try draft.body(original: original, latest: [latest])
    #expect(result["id"] as? Int == 23)
    #expect(result["name"] as? String == "Cinema")
    #expect(result["order"] as? Int == 6)
    #expect(result["icon"] as? String == "new.png")
    #expect(result["deviceIds"] as? [String] == ["3", "5", "10"])
    for key in ["startSequence", "stopSequence"] {
        #expect(result[key] as? NSArray == latest[key] as? NSArray)
    }
}

@Test func rejectStaleOrIncompleteActivity() throws {
    var row = activityRow()
    let original = try #require(Activity(row))
    var draft = try #require(original.settings)
    draft.name = "Changed"
    #expect(throws: HubError.self) { try draft.body(original: original, latest: []) }
    #expect(throws: HubError.self) { try draft.body(original: original, latest: [row, row]) }
    draft.deviceIDs.removeFirst()
    #expect(throws: HubError.self) { try draft.body(original: original, latest: [row]) }
    draft.deviceIDs.append("3")
    row["startSequence"] = []
    #expect(throws: HubError.self) { try draft.body(original: original, latest: [row]) }
    row["stopSequence"] = nil
    #expect(Activity(row)?.settings == nil)
    #expect(throws: HubError.self) { try draft.body(original: original, latest: [row]) }
}

@Test func composeActivity() throws {
    var draft = ActivitySettings(order: 1)
    draft.name = "Game"
    #expect(throws: HubError.self) { try draft.body(original: nil, latest: []) }
    draft.deviceIDs = ["3"]
    draft.start = [try SequenceStep(delay: 500), try SequenceStep(deviceID: "3", command: "HDMI2")]
    let body = try draft.body(original: nil, latest: [])
    #expect(body["id"] == nil)
    #expect(ActivitySettings(body) == draft)
    #expect(throws: HubError.self) { try SequenceStep(delay: 120001) }
}

@Test func patchOnlyChangedDeviceFields() throws {
    let device = try #require(Device(["id": 4, "name": "TV", "type": "TV", "commands": ["Play"]]))
    let latest = try #require(Device(["id": 4, "name": "Renamed", "type": "TV", "interDeviceDelay": 450]))
    var draft = device.settings
    draft.hiddenOnRemote = true
    draft.warmup = 2600
    let body = try draft.patch(original: device, latest: [latest])
    #expect(Set(body.keys) == ["deviceId", "hideOnRemote", "powerOnDelay"])
    #expect(body["deviceId"] as? String == "4")
    #expect(body["hideOnRemote"] as? Bool == true)
    #expect(body["powerOnDelay"] as? Int == 2600)
    #expect(throws: HubError.self) { try draft.patch(original: device, latest: []) }
    draft.name = "New"
    #expect(throws: HubError.self) { try draft.patch(original: device, latest: [latest]) }
    draft.repeatDelay = 10001
    #expect(throws: HubError.self) { try draft.patch(original: device, latest: [device]) }
}
