import AppleHubKit
import Foundation
import Testing

@testable import HarmonyMac

#if DEBUG
  @testable import DeviceLibrary
#endif

@MainActor @Test func loopbackWorkflows() async throws {
  let server = Process()
  let pipe = Pipe()
  server.executableURL = URL(fileURLWithPath: "/usr/bin/python3")
  server.arguments = [
    URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("fixture.py")
      .path, "0",
  ]
  server.standardOutput = pipe
  try server.run()
  defer { server.terminate() }
  let port = try #require(
    Int(
      String(decoding: pipe.fileHandleForReading.availableData, as: UTF8.self).trimmingCharacters(
        in: .whitespacesAndNewlines)))
  let host = "http://127.0.0.1:\(port)"
  @discardableResult func get(_ path: String, token: String? = nil) async throws -> [[Any]] {
    var request = URLRequest(url: URL(string: host + "/api/" + path)!)
    if let token { request.setValue("Bearer " + token, forHTTPHeaderField: "Authorization") }
    let (data, response) = try await URLSession.shared.data(for: request)
    try #require((response as? HTTPURLResponse)?.statusCode == 200)
    return try JSONSerialization.jsonObject(with: data) as? [[Any]] ?? []
  }
  try await get("test/reset")
  let s = Session(ephemeral: true, fixturePort: port)
  await s.connect(host)
  try #require(s.admin && s.online)
  for _ in 0..<50 where !s.listening { try await Task.sleep(for: .milliseconds(50)) }
  #expect(s.listening && s.lastButton[1] != nil)
  let a = try #require(s.activities.first)
  let d = try #require(s.devices.first)
  let entry = try #require(s.devices[2].catalog.first)
  let running = try #require(s.active)
  await s.perform(.start(running.id))
  s.selection = .activity(a.id)
  s.selection = .device(d.id)
  s.draft = .activity(a)
  var draft = try #require(a.settings)
  draft.start[0] = try draft.start[0].timed(delay: 550, hold: 600)
  await s.perform(.start(a.id))
  await s.perform(.direct("3", entry))
  await s.perform(.off)
  await s.perform(.pair)
  s.draft = nil
  try #require(try await get("log").isEmpty)
  let mapped = try #require(s.map.command(for: "DirectionUp", activityID: "2", devices: s.devices))
  #expect(mapped.name == "Up")
  await s.perform(.key(mapped))
  await s.perform(.direct("3", entry))
  await s.perform(.off)
  #expect(s.active == nil)
  await s.perform(.off)
  await s.perform(.start(a.id))
  #expect(s.active?.id == a.id)
  await s.perform(.start(a.id))
  await s.perform(.pair)
  #expect(s.bluetooth?.paired == true)
  s.draft = .activity(a)
  await s.save { try await $0.saveActivity(draft, original: a) }
  #expect(s.draft == nil)
  s.draft = .device(d)
  var settings = d.settings
  settings.hiddenOnRemote = true
  settings.emitterMask = 3
  await s.save { try await $0.saveDevice(settings, original: d) }
  #expect(s.devices.first?.settings == settings)
  s.draft = .activity(nil)
  var new = ActivitySettings(order: 9)
  new.name = "Studio"
  new.deviceIDs = ["3"]
  new.start = [try SequenceStep(deviceID: "3", command: entry)]
  await s.save { try await $0.saveActivity(new, original: nil) }
  #expect(s.activities.last?.settings?.start.first?.commandID == entry.id)
  let stale = try #require(s.activities.first)
  s.draft = .activity(stale)
  try await get("test/stale")
  await s.save { try await $0.saveActivity(draft, original: stale) }
  #expect(s.draft != nil && s.message?.contains("changed") == true)
  s.draft = nil
  s.online = false
  await s.perform(.off)
  try await get("test/operator")
  await s.refresh()
  #expect(s.online && !s.admin && s.remotes.isEmpty)
  await s.perform(.pair)
  s.draft = .device(d)
  await s.save { _ in Issue.record("Operator write") }
  let log = try await get("log")
  try #require(
    log.compactMap { $0[0] as? String } == [
      "ir-send", "ir-send", "poweroff", "activity", "bt-bd-remote", "activity-save", "device-save",
      "activity-save",
    ])
  let direct = try #require(log[1][1] as? [String: Any])
  #expect(direct["commandId"] as? String == entry.id && direct["plugin"] as? String == "player")
  let body = try #require(log[5][1] as? [String: Any])
  #expect((body["bindings"] as? [String: String])?["extra"] == "keep")
  let steps = try #require(body["startSequence"] as? [[String: Any]])
  #expect(steps.first?["custom"] as? Int == 42)
  #expect(steps.first?["hold"] as? Int == 600)
  #expect(steps.first?["delay"] as? Int == 550)
  #expect((log[6][1] as? [String: Any])?.count == 3)
  s.draft = nil
  s.message = "Saved to Hub."
  s.leave()
  #expect(s.message == nil && s.devices.isEmpty && s.current == nil)
  try await get("test/auth")
  await s.connect(host)
  #expect(s.login && s.hub == nil)
  await s.connect(host, user: "alex", password: "bad")
  #expect(s.login && s.message != nil)
  await s.connect(host, user: "alex", password: "demo")
  try #require(s.online && !s.login)
  let token = try #require(await s.api?.sessionToken())
  let resumed = try HubClient(address: host)
  await resumed.resumeSession(token: token)
  #expect(try await resumed.status().name == "Living Room")
  // The device library uses the same authenticated session and a fixed set of routes.
  let profile = Data(
    #"{"name":"CD","type":"Generic","controlPort":7,"commands":[{"name":"Play","raw":"0000 006D 0001 0000 0015 00AD"}]}"#
      .utf8)
  let created = try await resumed.libraryRequest("device-save", payload: profile)
  let saved = try #require(try JSONSerialization.jsonObject(with: created) as? [String: Any])
  let newID = try #require(saved["deviceId"] as? String)
  let imported = try await resumed.devices().first { $0.id == newID }
  #expect(imported?.catalog.first?.name == "Play")
  #if DEBUG
    // The catalog only supplies the missing IR buttons. Use the signed-in client
    // for inventory, verified installation and activity membership.
    let library = LibraryHub(request: { try await resumed.libraryRequest($0, payload: $1) })
    let catalog = DeviceLibraryView.sampleCatalog
    let results = try await ReadyWare.matches("CD-20", in: catalog)
    let match = try #require(results.first)
    let remote = try await ReadyWare.profile(for: match, in: catalog)
    let target = try #require(try await library.devices().first { $0.id == newID })
    let music = try #require(try await library.activities().first { $0.name == "Listen to music" })
    let missing = remote.missing(from: target)
    #expect(missing.map(\.name) == ["Pause", "Eject"])
    try await library.apply(Plan(target: target, commands: missing, changes: [music])) { _ in }
    let updated = try #require(try await library.devices().first { $0.id == newID })
    #expect(updated.codes["play"] == target.codes["play"])
    #expect(remote.missing(from: updated).isEmpty)
    let writes = Array(try await get("log", token: token).suffix(3))
    #expect(
      writes.compactMap { $0[0] as? String } == ["device-save", "commands-batch", "activity-save"])
    let initial = try #require(writes[0][1] as? [String: Any])
    #expect((initial["commands"] as? [[String: Any]])?.count == 1)
    let membership = try #require(writes[2][1] as? [String: Any])
    #expect(membership["deviceIds"] as? [String] == music.members + [newID])
    #expect((membership["bindings"] as? [String: String])?["extra"] == "keep")
  #endif
  do {
    _ = try await resumed.libraryRequest("poweroff", payload: Data("{}".utf8))
    Issue.record("Unexpected library request allowed")
  } catch { #expect(error as? HubError == .invalidAddress) }
  try await get("test/expire")
  await s.refresh()
  #expect(s.login && !s.online && s.hub == nil)
}
@MainActor @Test func handsetEvents() async throws {
  let s = Session(ephemeral: true)
  for k in ["Ha1", "Ha2", "Ha3", "Ha4", "RockerUp", "RockerDown"] {
    s.event(["type": "button", "button": k, "slot": 1, "action": "press"])
    #expect(s.pressed[1] == k)
  }
  s.event(["type": "button", "button": "RockerDown", "slot": 1, "action": "release"])
  for _ in 0..<50 where !s.pressed.isEmpty { try await Task.sleep(for: .milliseconds(50)) }
  #expect(s.pressed.isEmpty)
  s.event(["type": "device_state", "devices": [["device": "1", "power": "on", "input": "HDMI"]]])
  #expect(s.reported["1"] == "on • HDMI")
}

private func startFixture(_ scenario: String) throws -> (Process, Int) {
  let server = Process()
  let pipe = Pipe()
  server.executableURL = URL(fileURLWithPath: "/usr/bin/python3")
  server.arguments = [
    URL(fileURLWithPath: #filePath).deletingLastPathComponent().appendingPathComponent("fixture.py")
      .path,
    "0", scenario,
  ]
  server.standardOutput = pipe
  try server.run()
  let port = try #require(
    Int(
      String(decoding: pipe.fileHandleForReading.availableData, as: UTF8.self)
        .trimmingCharacters(in: .whitespacesAndNewlines)))
  return (server, port)
}

@MainActor @Test func reconnectRestoresActivityAndTimer() async throws {
  let (server, port) = try startFixture("--reconnect")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(port)"
  let s = Session(ephemeral: true, fixturePort: port)
  defer { s.leave() }
  await s.connect(host)
  try #require(s.login)
  await s.connect(host, user: "alex", password: "demo")
  for _ in 0..<80 where !s.listening { try await Task.sleep(for: .milliseconds(50)) }
  try #require(s.listening && s.canControl && s.active == nil)
  let button = try #require(s.devices.first?.catalog.first { $0.name == "DirectionUp" })
  await s.perform(.direct("1", button))
  await s.perform(.start("3"))
  for _ in 0..<160 where s.sleepUntil == nil { try await Task.sleep(for: .milliseconds(50)) }
  try #require(s.listening && s.active?.id == "3" && s.current?.state == 2)
  #expect(s.reported["1"] == "on • HDMI1")
  #expect(s.sleepSummary.contains("15 min"))
  await s.perform(.start("3"))
  let (data, _) = try await URLSession.shared.data(from: URL(string: host + "/api/test/reconnect")!)
  let log = try #require(try JSONSerialization.jsonObject(with: data) as? [String: Any])
  #expect(log["connections"] as? Int == 2)
  let writes = try #require(log["writes"] as? [[Any]])
  try #require(writes.compactMap { $0[0] as? String } == ["ir-send", "activity"])
  #expect((writes[1][1] as? [String: String])?["activity"] == "3")
  s.event(["type": "sleep_timer", "active": false])
  #expect(s.sleepUntil == nil && s.active?.id == "3")
  s.event(["type": "sleep_timer", "activity": "3", "active": true, "remainingS": 60])
  #expect(s.sleepUntil != nil)
  s.event(["type": "activity_state", "activity": 2, "state": 2])
  #expect(s.sleepUntil == nil && s.active?.id == "2")
  s.event([
    "type": "snapshot", "activity_state": ["activity": "3", "state": 2],
    "sleep_timer": ["active": true, "activity": "2", "remainingS": 120],
  ])
  #expect(s.sleepUntil == nil && s.active?.id == "3")
}

@MainActor @Test func authenticatedLifecycle() async throws {
  let (server, port) = try startFixture("--lifecycle")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(port)"
  @discardableResult func control(_ name: String) async throws -> [String: Int] {
    let url = URL(string: host + "/api/test/" + name)!
    let (data, _) = try await URLSession.shared.data(from: url)
    return try JSONDecoder().decode([String: Int].self, from: data)
  }
  let s = Session(ephemeral: true, fixturePort: port)
  defer { s.leave() }
  await s.connect(host)
  try #require(s.login)
  await s.connect(host, user: "alex", password: "demo")
  for _ in 0..<80 where !s.listening { try await Task.sleep(for: .milliseconds(50)) }
  let client = try #require(s.api)
  try #require(s.canControl && s.listening)
  #expect(s.hub?.policy?.sessionTTLSeconds == 86400)
  try await control("offline")
  await s.perform(.start("3"))
  #expect(!s.online && !s.login && s.message == HubError.unavailable)
  try await control("online")
  await s.refresh()
  #expect(s.online && s.api === client && s.active?.id == "2")
  try await control("forbidden")
  await s.perform(.start("3"))
  #expect(s.online && !s.login && s.message == HubError.http(403).localizedDescription)
  try await control("online")
  await s.perform(.start("3"))
  #expect(s.active?.id == "3")
  s.draft = .activity(s.active)
  try await control("expire")
  await s.refresh()
  #expect(s.login && !s.online && s.draft != nil && s.api == nil && s.liveTask == nil)
  #expect(s.message?.contains("Sign in again") == true)
  await s.refresh()
  await s.perform(.off)
  await #expect(throws: HubError.unauthorized) { try await client.powerOff() }
  s.closeDraft()
  #expect(s.login && s.hub == nil && s.message == HubError.unauthorized.localizedDescription)
  await s.connect(host, user: "alex", password: "demo")
  #expect(s.online && s.active?.id == "3")
  let stats = try await control("stats")
  #expect(stats == ["attempts": 3, "accepted": 1, "rejected": 1])
}

@MainActor @Test func rejectedSocketHandshake() async throws {
  let (server, port) = try startFixture("--lifecycle")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(port)"
  for mode in ["forbidden", "socket-expired"] {
    _ = try await URLSession.shared.data(from: URL(string: host + "/api/test/" + mode)!)
    let s = Session(ephemeral: true, fixturePort: port)
    defer { s.leave() }
    await s.connect(host)
    await s.connect(host, user: "alex", password: "demo")
    for _ in 0..<60 where s.message == nil { try await Task.sleep(for: .milliseconds(50)) }
    if mode == "forbidden" {
      #expect(s.online && !s.login && s.message == HubError.http(403).localizedDescription)
      await s.refresh()
      #expect(s.online && s.active?.id == "2")
    } else {
      #expect(s.login && s.liveTask == nil && s.api == nil)
      #expect(s.message == HubError.unauthorized.localizedDescription)
    }
  }
}

@discardableResult private func probe(_ host: String, _ action: String) async throws -> [String:
  Int]
{
  let (data, _) = try await URLSession.shared.data(from: URL(string: host + "/api/test/" + action)!)
  return try JSONDecoder().decode([String: Int].self, from: data)
}
@MainActor @Test func keepDraftDuringOutage() async throws {
  let (server, p) = try startFixture("--lifecycle")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(p)"
  let s = Session(ephemeral: true, fixturePort: p)
  defer {
    s.closeDraft()
    s.leave()
  }
  s.login = true
  await s.connect(host, user: "alex", password: "demo")
  let a = try #require(s.active)
  s.draft = .activity(a)
  var edit = try #require(a.settings)
  edit.name = "Fixture edit"
  let client = try #require(s.api)
  try await probe(host, "offline")
  await s.refresh()
  #expect(!s.online && !s.login && s.draft?.id == "a2" && s.api === client)
  try await probe(host, "online")
  await s.refresh()
  #expect(s.online && s.draft?.id == "a2" && s.api === client)
  let stats = try await probe(host, "stats")
  #expect(stats["attempts"] == 0)
  await s.save { try await $0.saveActivity(edit, original: a) }
  #expect(s.active?.name == "Fixture edit" && s.draft == nil)
  let saved = try await probe(host, "stats")
  #expect(saved["accepted"] == 1)
}

@MainActor @Test(arguments: ["hold", "deny"]) func switchWhileReading(mode: String) async throws {
  let (a, p) = try startFixture("--lifecycle")
  defer { a.terminate() }
  let (b, q) = try startFixture("--lifecycle")
  defer { b.terminate() }
  let first = "http://127.0.0.1:\(p)"
  let second = "http://127.0.0.1:\(q)"
  let s = Session(ephemeral: true, fixturePort: q)
  defer { s.leave() }
  let old = try HubClient(address: first)
  try await old.login(username: "alex", password: "demo")
  try await s.reload(old)
  s.api = old
  s.address = first
  try await probe(first, mode)
  // Keep the first worker alive to exercise identity guards even without cancellation.
  let worker = Task { await s.follow() }
  defer { worker.cancel() }
  for _ in 0..<100 {
    if try await probe(first, "waiting")["waiting"] == 1 { break }
    try await Task.sleep(for: .milliseconds(50))
  }
  let held = try await probe(first, "waiting")
  try #require(held["waiting"] == 1)
  s.leave()
  s.login = true
  await s.connect(second, user: "alex", password: "demo")
  let new = try #require(s.api)
  try await probe(first, "release")
  await worker.value
  #expect(s.api === new && s.online && !s.login && s.address == second && s.active?.id == "2")
  try await s.reload(new)
  for h in [first, second] {
    let stats = try await probe(h, "stats")
    #expect(stats["attempts"] == 0)
  }
}

@MainActor @Test(arguments: ["online", "offline", "ambiguous"]) func logoutReporting(mode: String)
  async throws
{
  let (server, p) = try startFixture("--lifecycle")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(p)"
  let s = Session(ephemeral: true, fixturePort: p)
  s.login = true
  await s.connect(host, user: "alex", password: "demo")
  let client = try #require(s.api)
  try await probe(host, mode)
  s.leave(signOut: true)
  await s.logoutTask?.value
  let stats = try await probe(host, "stats")
  #expect(stats["attempts"] == 1 && stats["accepted"] == (mode == "offline" ? 0 : 1))
  #expect(s.api == nil && !s.online)
  let token = await client.sessionToken()
  #expect(token == nil)
  if mode == "online" {
    #expect(s.message == nil)
  } else {
    #expect(s.message?.contains("didn’t confirm") == true)
  }
}

@MainActor @Test func oldSignOutCannotOverwriteNewLogin() async throws {
  let (server, p) = try startFixture("--lifecycle")
  defer { server.terminate() }
  let host = "http://127.0.0.1:\(p)"
  let s = Session(ephemeral: true, fixturePort: p)
  defer { s.leave() }
  s.login = true
  await s.connect(host, user: "alex", password: "demo")
  try await probe(host, "delay-logout")
  s.leave(signOut: true)
  let logout = try #require(s.logoutTask)
  for _ in 0..<50 {
    if try await probe(host, "waiting")["waiting"] == 1 { break }
    try await Task.sleep(for: .milliseconds(30))
  }
  let held = try await probe(host, "waiting")
  try #require(held["waiting"] == 1)
  s.login = true
  await s.connect(host, user: "alex", password: "demo")
  try await probe(host, "release")
  await logout.value
  #expect(s.online && s.message == nil && !s.login)
}
