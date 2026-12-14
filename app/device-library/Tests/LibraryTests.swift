import XCTest

@testable import DeviceLibrary

private let pronto = "0000 006D 0001 0000 0015 00AD"
private let original: Row = [
  "id": "42", "name": "Movie", "deviceIds": ["1", "98"],
  "startSequence": [["type": "Command", "deviceId": "1", "command": "On", "hold": 300]],
  "stopSequence": [Row](), "bindings": ["custom": "unchanged"], "order": 7,
]

private final class Fixture {
  var inventory: [Row] = [
    [
      "id": "1", "name": "TV", "type": "Television", "controlPort": 7,
      "commands": [["name": "Power", "raw": "LEARNED"]],
    ]
  ]
  var activity = original
  var writes = [String]()
  var interrupt = false
  var corrupt = false
  var hub: LibraryHub { LibraryHub(request: request) }

  func request(_ path: String, _ body: Data?) async throws -> Data {
    var result: Row = ["ok": true]
    if let body {
      XCTAssertLessThan(body.count, 65536)
      writes.append(path)
      var row = try XCTUnwrap(JSONSerialization.jsonObject(with: body) as? Row)
      switch path {
      case "device-save":
        XCTAssertNil(row["deviceId"])
        row["id"] = "9"
        if corrupt { row["commands"] = [] as [Row] }
        inventory.append(row)
        result["deviceId"] = "9"
      case "commands-batch":
        if interrupt { throw LibraryError("Disconnected") }
        let i = try XCTUnwrap(
          inventory.firstIndex { $0["id"] as? String == row["deviceId"] as? String })
        let batch = try XCTUnwrap(row["commands"] as? [Row])
        inventory[i]["commands"] = (inventory[i]["commands"] as! [Row]) + batch
        result["count"] = batch.count
      case "activity-save": activity = row
      default: XCTFail(path)
      }
    } else if path == "inventory" {
      result["devices"] = inventory
    } else if path == "activities" {
      result["activities"] = [activity]
    } else {
      XCTFail(path)
    }
    return try JSONSerialization.data(withJSONObject: result)
  }
}

final class LibraryTests: XCTestCase {
  func testFinder() throws {
    let url = ReadyWare.finder("C++ & TV#1")
    XCTAssertEqual(url.host, "readyware.net")
    XCTAssertEqual(url.fragment, "finder")
    XCTAssertEqual(
      URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems?.first?.value,
      "C++ & TV#1")
    XCTAssertFalse(url.absoluteString.contains("+"))
    let single = try Profile(
      Data(#"{"deviceId":"5","name":"Play","raw":"0000 006d 0001 0000 0015 00ad"}"#.utf8))
    XCTAssertEqual(single.commands, [Signal("Play", pronto)!])
    let file = Data(
      #"{"deviceId":"PASTE_YOUR_DEVICE_ID","commands":[{"name":"Play","raw":"0000 006D 0001 0000 0015 00AD"},{"name":"play","raw":"0000 006D 0001 0000 0015 00AD"},{"name":"Run","raw":"HTTP:x"},{"name":"<tag>","raw":"0000 006D 0001 0000 0015 00AD"}]}"#
        .utf8)
    let batch = try Profile(file)
    XCTAssertEqual(batch.commands, single.commands)
    XCTAssertEqual(batch.skipped, 3)
    for code in [
      "0000 006D 0002 0000 0015 00AD", "0000 0000 0001 0000 0015 00AD",
      "0000 006D 0001 0000 ZZZZ 00AD", "PLUGIN:test", "",
    ] {
      XCTAssertNil(Signal("Power", code))
    }
    XCTAssertThrowsError(try Profile(Data(repeating: 0, count: Profile.limit + 1)))
  }

  func testReadyWareFileToHub() async throws {
    let file = FileManager.default.temporaryDirectory.appendingPathComponent(
      UUID().uuidString + ".json")
    defer { try? FileManager.default.removeItem(at: file) }
    let data = Data(
      #"{"deviceId":"1","commands":[{"name":"Power","raw":"0000 006D 0000 0001 0015 00AD","port":5,"plugin":"unknown","httpPath":"/unused"}]}"#
        .utf8)
    try data.write(to: file)
    let profile = try ReadyWare.read(file)
    let f = Fixture()
    try await f.hub.apply(Plan(name: "New device", commands: profile.commands)) { _ in }
    XCTAssertEqual(try Equipment(f.inventory[0]).codes["power"], "LEARNED")
    let saved = try XCTUnwrap(f.inventory[1]["commands"] as? [Row])
    XCTAssertEqual(Set(saved[0].keys), ["raw", "name"])
    XCTAssertEqual(f.writes, ["device-save"])
  }

  func testUnsupportedDevicesAndIncompleteActivities() throws {
    for kind in ["Combined", "Bluetooth", "MQTT", "BT", "TCP"] {
      XCTAssertFalse(
        try Equipment(["id": "1", "name": "TV", "type": kind, "controlPort": 7, "commands": []])
          .infrared)
    }
    var broken = original
    broken.removeValue(forKey: "startSequence")
    XCTAssertThrowsError(try Scene(broken))
    var keypad = original
    keypad["numpadDevice"] = "98"
    XCTAssertThrowsError(try Scene(keypad).patch("98", include: false))
  }

  func testArchive() async throws {
    let documents = [
      "manifest.json": #"{"schemaVersion":2,"generated":"2026-11-10"}"#,
      "index.json": #"[{"n":"Sony","s":"Sony","c":2}]"#,
      "devices/Sony/index.json":
        #"[{"m":null,"f":"other.json","id":3},{"m":"CDP-222ES","f":"a.json","id":744}]"#,
      "devices/Sony/a.json": #"{"globalDeviceId":744,"codeset":"codesets/e4/a.json"}"#,
      "devices/Sony/other.json": #"{"globalDeviceId":3,"codeset":null}"#,
      "codesets/e4/a.json":
        #"{"commands":[{"name":"Play","pronto":"0000 006D 0001 0000 0015 00AD"},{"name":"No code"}]}"#,
    ]
    let archive = Archive { url in
      XCTAssertEqual(url.host, "raw.githubusercontent.com")
      let path = String(url.path.split(separator: "/").dropFirst(3).joined(separator: "/"))
      return Data(try XCTUnwrap(documents[path]).utf8)
    }
    let (version, brands) = try await archive.index()
    XCTAssertEqual(version, "2026-11-10")
    let models = try await archive.models(brands[0])
    let found = try XCTUnwrap(Entry.matches(models, "cdp 222es").first)
    let profile = try await archive.profile(brands[0], found)
    XCTAssertEqual(profile.commands.count, 1)
    XCTAssertEqual(profile.skipped, 1)
    do {
      _ = try await archive.profile(brands[0], models[0])
      XCTFail()
    } catch is LibraryError {}
    do {
      _ = try await archive.read("devices/../a.json")
      XCTFail()
    } catch is LibraryError {}
  }

  func testSaveAndRemoveMembershipKeepsOtherFields() async throws {
    let f = Fixture()
    let plan = Plan(name: "CD", commands: [Signal("Play", pronto)!], changes: [try Scene(original)])
    try await f.hub.apply(plan) { _ in }
    XCTAssertEqual(f.writes, ["device-save", "activity-save"])
    XCTAssertEqual(f.activity["deviceIds"] as? [String], ["1", "98", "9"])
    let target = try Equipment(f.inventory[1])
    try await f.hub.apply(Plan(target: target, changes: [try Scene(f.activity)])) { _ in }
    XCTAssertTrue(NSDictionary(dictionary: original).isEqual(to: f.activity))
    XCTAssertThrowsError(try Scene(original).patch("1", include: false))
  }

  func testConflictOrFailedVerificationStopsBeforeAssignment() async throws {
    let f = Fixture()
    let plan = Plan(name: "CD", commands: [Signal("Play", pronto)!], changes: [try Scene(original)])
    f.activity["name"] = "Updated"
    do {
      try await f.hub.apply(plan) { _ in }
      XCTFail()
    } catch is LibraryError {}
    XCTAssertTrue(f.writes.isEmpty)
    f.activity = original
    f.corrupt = true
    do {
      try await f.hub.apply(plan) { _ in }
      XCTFail()
    } catch is LibraryError {}
    XCTAssertEqual(f.writes, ["device-save"])
    do {
      try await f.hub.apply(plan) { _ in }
      XCTFail()
    } catch is LibraryError {}
    XCTAssertEqual(f.inventory.count, 2)
  }

  func testLearnedCommandsProtected() async throws {
    let f = Fixture()
    let tv = try Equipment(f.inventory[0])
    let plan = Plan(target: tv, commands: [Signal("POWER", pronto)!])
    do {
      try await f.hub.apply(plan) { _ in }
      XCTFail()
    } catch is LibraryError {}
    XCTAssertTrue(f.writes.isEmpty)
    try await f.hub.apply(Plan(target: tv, commands: [Signal("Mute", pronto)!])) { _ in }
    XCTAssertEqual(try Equipment(f.inventory[0]).codes["power"], "LEARNED")
    XCTAssertEqual(f.writes, ["commands-batch"])
  }

  func testInterruptedBatchResume() async throws {
    let f = Fixture()
    let signals = (1...160).map {
      Signal("Key\($0)", "0000 006D 0032 0000" + String(repeating: " 0015 00AD", count: 50))!
    }
    var plan = Plan(name: "Den", commands: signals, changes: [try Scene(original)])
    f.interrupt = true
    do {
      try await f.hub.apply(plan) { _ in }
      XCTFail()
    } catch is LibraryError {}
    XCTAssertEqual(f.writes, ["device-save", "commands-batch"])
    let prior = try Equipment(f.inventory[1])
    f.interrupt = false
    plan.target = prior
    plan.commands = signals.filter { prior.codes[$0.name.lowercased()] == nil }
    try await f.hub.apply(plan) { _ in }
    XCTAssertEqual(f.inventory.count, 2)
    XCTAssertEqual(try Equipment(f.inventory[1]).codes.count, 160)
    XCTAssertEqual(f.writes.last, "activity-save")
  }
}

private actor TestCatalog: ReadyWareCatalog {
  static let first = ReadyWareMatch(id: "a", brand: "Example", model: "A", category: "TV")
  static let second = ReadyWareMatch(id: "b", brand: "Example", model: "B", category: "TV")
  let rows: [ReadyWareMatch]
  let detail: ReadyWareMatch
  let data: Data
  var requests = [String]()

  init(
    rows: [ReadyWareMatch] = [first, second], detail: ReadyWareMatch = second,
    data: Data = Data()
  ) {
    self.rows = rows
    self.detail = detail
    self.data = data
  }

  func search(_ query: String) async throws -> [ReadyWareMatch] {
    requests.append(query)
    return rows
  }

  func remote(id: String) async throws -> (match: ReadyWareMatch, harmonyJSON: Data) {
    requests.append(id)
    return (detail, data)
  }
}

extension LibraryTests {
  func testSearchToSelectedCommands() async throws {
    let fixture = Fixture()
    let data = try JSONSerialization.data(
      withJSONObject: [
        "deviceId": "98",
        "commands": [
          ["name": "POWER", "raw": pronto], ["name": "Mute", "raw": pronto],
          ["name": "mute", "raw": pronto], ["name": "Input", "raw": pronto],
          ["name": "Other", "raw": "PLUGIN:test"],
        ],
      ] as Row)
    let provider = TestCatalog(data: data)
    let matches = try await ReadyWare.matches(" Example ", in: provider)
    let afterSearch = await provider.requests
    XCTAssertEqual(afterSearch, ["Example"])
    let picked = try XCTUnwrap(matches.last)
    XCTAssertEqual(picked.plan.name, "Example B")
    let profile = try await ReadyWare.profile(for: picked, in: provider)
    let afterPreview = await provider.requests
    XCTAssertEqual(afterPreview, ["Example", "b"])
    XCTAssertEqual(profile.commands, try Profile(data).commands)
    XCTAssertEqual(profile.skipped, 2)
    let target = try Equipment(fixture.inventory[0])
    let choices = profile.missing(from: target)
    XCTAssertEqual(choices.map(\.name), ["Mute", "Input"])
    XCTAssertTrue(fixture.writes.isEmpty)
    var plan = picked.plan
    plan.target = target
    plan.commands = choices.filter { $0.name == "Mute" }
    try await fixture.hub.apply(plan) { _ in }
    XCTAssertEqual(fixture.writes, ["commands-batch"])
    XCTAssertEqual(try Equipment(fixture.inventory[0]).codes, ["power": "LEARNED", "mute": pronto])
    XCTAssertTrue(NSDictionary(dictionary: original).isEqual(to: fixture.activity))
  }

  func testCatalogRejectsInvalidSearchAndMismatchedDetail() async throws {
    let empty = TestCatalog(rows: [])
    for query in [" ", String(repeating: "x", count: 81), "A\nB"] {
      do {
        _ = try await ReadyWare.matches(query, in: empty)
        XCTFail()
      } catch is LibraryError {}
    }
    let calls = await empty.requests
    XCTAssertTrue(calls.isEmpty)
    let missing = try await ReadyWare.matches("none", in: empty)
    XCTAssertTrue(missing.isEmpty)
    let a = TestCatalog.first
    let broken = ReadyWareMatch(id: "c", brand: " ", model: "A", category: "TV")
    for rows in [
      [a, a], [broken],
      (0...50).map {
        ReadyWareMatch(id: String($0), brand: "Demo", model: "A", category: "TV")
      },
    ] {
      do {
        _ = try await ReadyWare.matches("A", in: TestCatalog(rows: rows))
        XCTFail()
      } catch is LibraryError {}
    }
    let valid = try JSONSerialization.data(withJSONObject: ["name": "Mute", "raw": pronto])
    let renamed = ReadyWareMatch(id: a.id, brand: "Example", model: "Other", category: "TV")
    for provider in [
      TestCatalog(data: valid), TestCatalog(detail: renamed, data: valid),
      TestCatalog(detail: a, data: Data("{}".utf8)),
    ] {
      do {
        _ = try await ReadyWare.profile(for: a, in: provider)
        XCTFail()
      } catch is LibraryError {}
    }
  }
}

#if DEBUG && os(macOS)
  extension LibraryTests {
    func testSampleCatalogOnMac() async throws {
      let catalog = await DeviceLibraryView.sampleCatalog
      let players = try await ReadyWare.matches("CD 20", in: catalog)
      XCTAssertEqual(players.map(\.model), ["CD-20", "CD-200"])
      let match = try XCTUnwrap(players.first)
      let profile = try await ReadyWare.profile(for: match, in: catalog)
      XCTAssertEqual(profile.commands.map(\.name), ["Play", "Pause", "Eject"])
      let fixture = Fixture()
      var plan = match.plan
      plan.commands = Array(profile.commands.prefix(2))
      plan.changes = [try Scene(original)]
      try await fixture.hub.apply(plan) { _ in }
      XCTAssertEqual(fixture.activity["deviceIds"] as? [String], ["1", "98", "9"])
      let installed = try Equipment(fixture.inventory[1])
      let missing = profile.missing(from: installed)
      XCTAssertEqual(missing.map(\.name), ["Eject"])
      try await fixture.hub.apply(Plan(target: installed, commands: missing)) { _ in }
      XCTAssertEqual(fixture.writes, ["device-save", "activity-save", "commands-batch"])
    }
  }
#endif
