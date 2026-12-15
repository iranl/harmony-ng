#if HNG_INPUT
import AppleHubKit
import Foundation
import Testing
@testable import HarmonyMac

@MainActor private final class TVFixture {
  typealias JSON = [String: Any]
  var plugin: JSON = [
    "id": "apple-tv", "name": "Apple TV", "version": "1.1.0", "enabled": true, "running": true,
    "manifest": ["homepage": "https://github.com/iranl/harmony-ng-plugins/tree/main/apple-tv",
                 "pairing": ["type": "pin_display", "pin_length": 4]],
    "device_definition": [
      "config_fields": [["key":"host"], ["key":"port","type":"number"]],
      "default_commands": [["name":"Home","keyCode":"PLUGIN:apple-tv:Home"]]
    ]
  ]
  var ir: JSON = ["id":3, "type":"IR", "manufacturer":"Apple", "model":"Apple TV",
                  "name":"Den IR", "commands":[["name":"Home","keyCode":"123","id":"home"],
                                                 ["name":"Learned","keyCode":"456","id":"learned"]]]
  var net: JSON = ["id":"8","name":"Den TV","plugin":"apple-tv","type":"plugin:apple-tv",
                   "config":["host":"tv.local","port":49153,"mac":"02:00:00:00:00:01"]]
  var hasNetwork = true
  var dropReceipt = false
  var loseReadback = false
  var wrongHost = false
  var writes = [String]()
  func call(_ route: String, _ data: Data?) async throws -> Data {
    func json(_ value: JSON) throws -> Data { try JSONSerialization.data(withJSONObject: value) }
    if route == "plugins" { return try json(["platform":"v4","plugins":[plugin]]) }
    if route == "devices" {
      if loseReadback && writes.contains("update") { throw URLError(.networkConnectionLost) }
      return try json(["devices":hasNetwork ? [ir,net] : [ir]])
    }
    let requestData = try #require(data)
    let body = try #require(try JSONSerialization.jsonObject(with: requestData) as? JSON)
    writes.append(route)
    switch route {
    case "pair":
      #expect(body["host"] as? String == "tv.local")
      #expect(body["port"] as? Int == 49153)
      if body["action"] as? String == "start" { return try json(["ok":true,"stage":"pin"]) }
      #expect(body["pin"] as? String == "0012")
      return try json(["ok":true,"stage":"done"])
    case "new":
      net["name"] = body["name"]
      hasNetwork = true
      if wrongHost { net["config"] = ["host":"other.local","port":49153] }
      return try json(["ok":true,"deviceId":8])
    case "update":
      if body["hideOnRemote"] as? Bool == true {
        #expect(ir["type"] as? String == "Combined")
        #expect(body["deviceId"] as? String == "8")
        net["hideOnRemote"] = true
        net["hideInDevicesTab"] = true
        return try json(["ok":true,"deviceId":"8"])
      }
      #expect(body["deviceId"] as? String == "3")
      ir.merge(body) { _, value in value }
      if dropReceipt { throw URLError(.networkConnectionLost) }
      return try json(["ok":true,"id":"3"])
    default: throw HubError.invalidAddress
    }
  }
  func combine() async throws -> TelevisionSetup {
    let setup = TelevisionSetup(exchange: call)
    await setup.load()
    setup.use(try #require(setup.saved.first))
    #expect(setup.choice?.kind == "use")
    let combine = try #require(setup.options.first { $0.kind == "combine" })
    setup.choice = combine
    #expect(writes.isEmpty)
    return setup
  }
}

@MainActor @Test func televisionCombinesWithoutLosingLearnedCommands() async throws {
  let server = TVFixture()
  let setup = try await server.combine()
  await setup.save()
  #expect(setup.stage == .done)
  #expect(server.writes == ["update","update"])
  let commands = try #require(server.ir["commands"] as? [TVFixture.JSON])
  #expect(commands.contains { $0["id"] as? String == "learned" && $0["keyCode"] as? String == "456" })
  #expect(commands.contains { $0["id"] as? String == "home" && $0["irKeyCode"] as? String == "123" })
}

@MainActor @Test(arguments: ["lost", "readback", "changed", "disabled", "version", "pending"])
func televisionRejectsStaleAndInterruptedSaves(mode: String) async throws {
  let server = TVFixture()
  let setup = try await server.combine()
  switch mode {
  case "lost": server.dropReceipt = true
  case "readback": server.loseReadback = true
  case "changed": server.ir["name"] = "Changed"
  case "disabled": server.plugin["enabled"] = false
  case "version": server.plugin["version"] = "9.0"
  default: server.plugin["update_pending"] = true
  }
  await setup.save()
  await setup.save()
  #expect(setup.stage == .interrupted)
  #expect(server.writes.count == (["lost","readback"].contains(mode) ? 1 : 0))
  #expect(server.net["hideInDevicesTab"] == nil)
}

@MainActor @Test(arguments: [false,true])
func televisionFourDigitPairingAndNewDevice(wrongHost: Bool) async throws {
  let server = TVFixture()
  server.hasNetwork = false
  server.wrongHost = wrongHost
  let setup = TelevisionSetup(exchange: server.call)
  await setup.load()
  setup.host = "https://example.invalid/path"
  await setup.pair()
  #expect(server.writes.isEmpty)
  setup.host = "tv.local"
  setup.port = "49153"
  await setup.pair()
  #expect(setup.stage == .code)
  setup.pin = "abc1"
  await setup.pair()
  #expect(server.writes == ["pair"])
  setup.pin = "0012"
  await setup.pair()
  #expect(setup.pin.isEmpty)
  #expect(setup.stage == .review)
  #expect(setup.choice?.kind == "new")
  await setup.save()
  #expect(server.writes == ["pair","pair","new"])
  #expect(setup.stage == (wrongHost ? .interrupted : .done))
}

@MainActor @Test func televisionDoesNotPairUnrecognizedPlugin() async {
  let server = TVFixture()
  server.plugin["manifest"] = ["homepage":"https://example.invalid/private",
                               "pairing":["type":"pin_display","pin_length":4]]
  let setup = TelevisionSetup(exchange: server.call)
  await setup.load()
  #expect(setup.stage == .interrupted)
  #expect(server.writes.isEmpty)
}
#endif
