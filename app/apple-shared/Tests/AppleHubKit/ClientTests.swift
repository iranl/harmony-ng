import Foundation
import Testing
@testable import AppleHubKit

private final class Fixture: URLProtocol, @unchecked Sendable {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let url = request.url!
        var response = #"{"ok":true}"#
        var status = 200
        if request.httpMethod == "DELETE" {
            #expect(url.path == "/api/auth/tokens" && url.query == "id=tok_1234abcd")
            if url.host == "ambiguous.invalid" { response = "{}" }
        } else if request.httpMethod == "POST" {
            var data = request.httpBody ?? Data()
            if let stream = request.httpBodyStream {
                stream.open()
                defer { stream.close() }
                var buffer = [UInt8](repeating: 0, count: 512)
                while stream.hasBytesAvailable {
                    let count = stream.read(&buffer, maxLength: buffer.count)
                    if count <= 0 { break }
                    data.append(contentsOf: buffer.prefix(count))
                }
            }
            let json = (try? JSONSerialization.jsonObject(with: data)) as? Object
            #expect(request.value(forHTTPHeaderField: "Content-Type") == "application/json")
            switch url.path {
            case "/api/auth/token":
                #expect(json?["username"] as? String == "alex")
                #expect(json?["password"] as? String == "fixture")
                response = #"{"access_token":"token","expires_in":86400}"#
            case "/api/activity": #expect(json?["activity"] as? String == "42")
            case "/api/sleep-timer":
                #expect(json?["activity"] as? String == "42")
                switch json?["minutes"] as? Int {
                case 30: response = #"{"active":true,"activity":"42","remainingS":1800}"#
                case 0: response = #"{"active":false,"activity":null,"remainingS":null}"#
                default: Issue.record("Unexpected timer duration")
                }
            case "/api/ir-send":
                #expect(json?["deviceId"] as? String == "5")
                #expect(json?["command"] as? String == "Select")
                #expect(json?["live"] as? Bool == true)
            case "/api/bt-bd-remote":
                #expect(json?["action"] as? String == (url.host == "slots.invalid" ? "forget" : "pair"))
            case "/api/rf/unpair": #expect(json?["slot"] as? Int == 2 && url.host == "slots.invalid")
            case "/api/rf/pair": #expect(url.query == "slot=3" && url.host == "slots.invalid")
            case "/api/poweroff", "/api/auth/logout": #expect(json?.isEmpty == true)
            #if os(macOS)
            case "/api/plugins/pair", "/ir/new-device", "/api/device-save":
                #expect(url.host == "tv-admin.invalid")
                #expect(request.value(forHTTPHeaderField: "Authorization") == "Bearer token")
                if url.path == "/api/plugins/pair" {
                    #expect(json?["id"] as? String == "apple-tv")
                    #expect(request.timeoutInterval == 25)
                } else {
                    #expect(json?["plugin"] as? String == "apple-tv")
                }
                response = #"{"route":""# + url.path + #""}"#
            #endif
            default: Issue.record("Unexpected POST")
            }
        } else {
            switch url.path {
            case "/api/auth/me":
                switch url.host {
                case "open.invalid": response = #"{"auth_enabled":false,"authenticated":true}"#
                case "rc.invalid": response = #"{"auth_enabled":true,"authenticated":true,"lifecycle":{"version":1,"session_ttl_seconds":86400,"session_sliding":false,"pat_expires":false,"future":42}}"#
                default: response = #"{"auth_enabled":true,"authenticated":true}"#
                }
            case "/api/status":
                if request.value(forHTTPHeaderField: "Authorization") != "Bearer token" { status = 401 }
                switch url.host {
                case "tv-admin.invalid": response = #"{"hub_id":"fixture-TV","auth_enabled":true,"role":"admin"}"#
                case "tv-open.invalid": response = #"{"hub_id":"fixture-TV","auth_enabled":false,"role":"admin"}"#
                case "tv-user.invalid": response = #"{"hub_id":"fixture-TV","auth_enabled":true,"role":"user"}"#
                case "tv-moved.invalid": response = #"{"hub_id":"fixture-other","auth_enabled":true,"role":"admin"}"#
                case "current.invalid": response = #"{"hub_name":"A","hub_id":"fixture-A","role":"admin","mem_total_kb":31000}"#
                case "moved.invalid": response = #"{"hub_name":"A","hub_id":"fixture-A","role":"admin"}"#
                case "reused.invalid": response = #"{"hub_name":"A","hub_id":"fixture-B","role":"user"}"#
                case "legacy.invalid", "denied.invalid":
                    response = #"{"hub_name":"Older","role":"admin"}"#
                case "new.invalid":
                    response = #"{"hub_name":"New","role":"admin","mem_total_kb":59000}"#
                default: response = #"{"hub_name":"Den","role":"user"}"#
                }
            case "/api/system-info":
                switch url.host {
                case "legacy.invalid": response = #"{"mem_total_kb":30000,"mem_free_kb":100}"#
                case "denied.invalid": status = 403
                default: Issue.record("Unexpected system info request")
                }
            case "/api/activities": response = #"{"activities":[{"id":42,"name":"Watch","deviceIds":[5,"7"]}]}"#
            case "/api/activity": response = #"{"activity":42,"state":1}"#
            case "/api/sleep-timer": response = #"{"active":true,"activity":42,"remainingS":725}"#
            case "/api/bt-status" where url.host == "slots.invalid":
                response = #"{"bd_remote":{"addr":"02:00:00:00:00:01"}}"#
            case "/api/rf/status" where url.host == "slots.invalid":
                response = #"{"slots":[{"slot":2,"active":true,"rf_address":"0000abcd","model":"elite"}]}"#
            case "/api/plugins" where url.host == "legacy.invalid": status = 404
            case "/api/bt-status": response = #"{"bd_remote":{"addr":"00:00:00:00:00:00","pairing":true}}"#
            case "/api/rf/status": status = 403
            case "/api/inventory": response = #"{"ok":false,"error":"busy"}"#
            default: Issue.record("Unexpected GET")
            }
        }
        let http = HTTPURLResponse(url: url, statusCode: status, httpVersion: nil, headerFields: nil)!
        client?.urlProtocol(self, didReceive: http, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(response.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }
}

private func fixture(_ address: String = "hub.invalid") throws -> HubClient {
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [Fixture.self]
    return try HubClient(address: address, session: URLSession(configuration: config))
}

@Test func addresses() throws {
    #expect(try fixture().origin.absoluteString == "http://hub.invalid:8089")
    #expect(try HubClient(address: " https://hub.local/ ").origin.absoluteString == "https://hub.local")
    for value in ["", "ftp://example.org", "host:70000", "host/test", "user@host", "host?secret"] {
        #expect(throws: HubError.invalidAddress) { try HubClient(address: value) }
    }
}

@Test func sessionLifetime() async throws {
    let client = try fixture()
    await #expect(throws: HubError.unauthorized) { try await client.status() }
    try await client.login(username: "  alex  ", password: "fixture")
    let hub = try await client.status()
    #expect(!hub.isAdmin && hub.name == "Den")
    try await client.logout()
    await #expect(throws: HubError.unauthorized) { try await client.status() }
}

@Test func commandsAndPairing() async throws {
    let client = try fixture()
    let activity = try await client.activities().first
    #expect(activity?.id == "42" && activity?.deviceIDs == ["5", "7"])
    try await client.start(activityID: "42")
    #expect(try await client.currentActivity().transitioning)
    try await client.send(deviceID: "5", command: "Select")
    try await client.powerOff()
    try await client.pairPS3()
    let bt = try await client.bluetooth()
    #expect(bt.pairing && !bt.paired)
    #expect(BluetoothStatus(["bd_remote": ["addr": "10:20:30:40:50:60"]]).paired)
    await #expect(throws: HubError.http(403)) { try await client.remotes() }
    await #expect(throws: HubError.rejected("busy")) { try await client.devices() }
}

@Test func mappingPriorities() {
    let devices = [Device(["id":5,"type":"Television","commands":["Vol Up","Up","OK"]])!,
                   Device(["id":"7","type":"Receiver","commands":[["name":"VolumeUp"]]])!]
    let map = RemoteMapping(["activities": ["42": ["Select":[:], "Back":["deviceId":5,"command":"Return"]],
                                             "-1":["Back":["deviceId":"7","command":"Exit"]]]])
    func key(_ name: String, _ id: String = "42") -> Command? { map.command(for: name, activityID: id, devices: devices) }
    #expect(key("Select") == nil)
    #expect(key("Back")?.name == "Return")
    #expect(key("Back","20")?.name == "Exit")
    #expect(key("VolumeUp")?.deviceID == "7")
    #expect(key("DirectionUp")?.name == "Up")
}

@Test func watchSleepTimer() async throws {
    let client = try fixture()
    #expect(try await client.sleepTimer(for: "42") == 725)
    #expect(try await client.sleepTimer(for: "42", minutes: 30) == 1800)
    #expect(try await client.sleepTimer(for: "42", minutes: 0) == nil)
    await #expect(throws: HubError.http(409)) { try await client.sleepTimer(for: "7") }
    for invalid in [-1, 241] {
        await #expect(throws: HubError.invalidResponse) {
            try await client.sleepTimer(for: "42", minutes: invalid)
        }
    }
}

@Test func reconnectSnapshotTimerIsBoundToRunningActivity() throws {
    let state = try #require(ActivityState(payload: ["activity": 3, "state": 2]))
    var timer: [String: Any] = ["activity": "3", "active": true, "remainingS": 895]
    #expect(state.remainingSleepSeconds(timer) == 895)
    #expect(state.remainingSleepSeconds(nil) == nil)
    #expect(ActivityState(payload: ["activity": 3, "state": 1])?.remainingSleepSeconds(timer) == nil)
    #expect(ActivityState(payload: ["activity": 3, "state": false]) == nil)
    #expect(ActivityState(payload: ["activity": 4, "state": 2])?.remainingSleepSeconds(timer) == nil)
    for value: Any in [0, -1, 14401, true, "900"] as [Any] {
        timer["remainingS"] = value
        #expect(state.remainingSleepSeconds(timer) == nil)
    }
}

@Test func onlyRejectedGrantsStopRequests() async throws {
    let client = try fixture()
    await client.resumeSession(token: "revoked")
    await #expect(throws: HubError.unauthorized) { try await client.status() }
    #expect(await client.sessionToken() == nil)
    // This fixture normally serves activities even without a bearer.
    await #expect(throws: HubError.unauthorized) { try await client.activities() }
    await #expect(throws: HubError.unauthorized) { try await client.eventSocket() }
    try await client.login(username: "alex", password: "fixture")
    await #expect(throws: HubError.http(403)) { try await client.remotes() }
    #expect(try await client.status().name == "Den")
    #expect(HubError.message(for: URLError(.timedOut)) == HubError.unavailable)
    #expect(HubError.message(for: URLError(.serverCertificateUntrusted)) != HubError.unavailable)
    #expect(HubError.http(503).localizedDescription == HubError.unavailable)
}

@Test func sessionPolicyIsNotAnExpiryClock() async throws {
    for address in ["hub.invalid", "rc.invalid", "open.invalid"] {
        let api = try fixture(address)
        try await api.login(username: "alex", password: "fixture")
        #expect(await api.issuedLifetimeSeconds == 86400)
        if address == "open.invalid" {
            await #expect(throws: HubError.self) { try await api.status() }
            continue
        }
        let info = try await api.status()
        #expect(!info.isAdmin)
        if address == "rc.invalid" {
            let policy = try #require(info.policy)
            #expect(policy.sessionTTLSeconds == 86400 && !policy.sliding && !policy.personalTokensExpire)
        } else { #expect(info.policy == nil) }
        await api.resumeSession(token: "token")
        #expect(await api.issuedLifetimeSeconds == nil)
        _ = try await api.status()
        #expect(await api.issuedLifetimeSeconds == nil)
    }
    #expect(AccessPolicy.read(["version": 2]) == nil)
}

@Test func logoutDoesNotRevokeAPersonalToken() async throws {
    let api = try fixture()
    await api.resumeSession(token: "pat_fixture")
    await #expect(throws: HubError.invalidResponse) { try await api.logout() }
    #expect(await api.sessionToken() == nil)
    let unconfirmed = try fixture("ambiguous.invalid")
    await unconfirmed.resumeSession(token: "pat_fixture")
    await #expect(throws: HubError.invalidResponse) {
        try await unconfirmed.revokeDeviceToken(id: "tok_1234abcd")
    }
    await api.resumeSession(token: "pat_fixture")
    try await api.revokeDeviceToken(id: "tok_1234abcd")
}

@Test func hubRAM() async throws {
    for kb in [24576, 32768] { #expect(HubStatus.ram(kb) == "32 MB RAM") }
    for kb in [57344, 65536] { #expect(HubStatus.ram(kb) == "64 MB RAM") }
    for kb: Any in [24575, 32769, 57343, 65537, true, "30000"] as [Any] {
        #expect(HubStatus.ram(kb) == "RAM unknown")
    }
    for (host, expected) in [("legacy.invalid", "32 MB RAM"), ("new.invalid", "64 MB RAM"),
                             ("denied.invalid", "RAM unknown"), ("hub.invalid", "RAM unknown")] {
        let client = try fixture(host)
        await client.resumeSession(token: "token")
        for _ in 0..<2 {
            let status = try await client.status(includeLegacyRAM: true)
            #expect(status.ramLabel == expected)
        }
    }
}

private func memoryTXT(_ fields: String...) -> Data {
    var data = Data()
    for field in fields {
        data.append(UInt8(field.utf8.count))
        data.append(contentsOf: field.utf8)
    }
    return data
}

@Test @MainActor func discoveryMemory() {
    let now = ContinuousClock.now
    let store = HubMemory()
    let first = UUID(), second = UUID()
    for value in ["", " 32", "064", "32.0", "32 MB", "128", "64\u{0}"] {
        #expect(MemoryAdvertisement(memoryTXT("ram_mb=" + value)).label == nil)
    }
    #expect(MemoryAdvertisement(memoryTXT("ram_mb=32", "RAM_MB=64")).label == nil)
    #expect(MemoryAdvertisement(memoryTXT("ram_mb=32").dropLast()).label == nil)
    store.update(first, MemoryAdvertisement(memoryTXT("id=A", "ram_mb=32"), now: now))
    store.update(second, MemoryAdvertisement(memoryTXT("id=B", "RAM_MB=64"), now: now))
    #expect(store.picker(first, now: now) == "32 MB RAM")
    #expect(store.picker(second, now: now) == "64 MB RAM")
    #expect(store.picker(first, now: now.advanced(by: .seconds(60))) == "RAM unknown")
    store.confirm("A", "64 MB RAM")
    #expect(store.prior("A", now: now) == "32 MB RAM")
    #expect(store.prior("A", now: now.advanced(by: .seconds(61))) == "64 MB RAM")
    store.update(first, nil)
    #expect(store.picker(first) == "RAM unknown")
    store.update(first, MemoryAdvertisement(memoryTXT("id=C")))
    store.update(second, MemoryAdvertisement(memoryTXT("id=A")))
    #expect(store.picker(first) == "RAM unknown")
    #expect(store.picker(second) == "64 MB RAM")
    store.confirm("unknown", "64 MB RAM")
    #expect(store.prior("unknown") == nil)
}

@Test @MainActor func authenticatedMemoryWins() async throws {
    let key = UUID()
    let cache = HubMemory.shared
    cache.update(key, MemoryAdvertisement(memoryTXT("id=fixture-A", "ram_mb=64")))
    defer { cache.update(key, nil) }
    for (host, expected) in [("current.invalid", "32 MB RAM"), ("moved.invalid", "64 MB RAM"),
                             ("reused.invalid", "RAM unknown")] {
        let client = try fixture(host)
        await client.resumeSession(token: "token")
        let status = try await client.status(includeLegacyRAM: true)
        #expect(status.ramLabel == expected)
    }
    cache.update(key, nil)
    let moved = try fixture("moved.invalid")
    await moved.resumeSession(token: "token")
    let status = try await moved.status(includeLegacyRAM: true)
    #expect(status.ramLabel == "32 MB RAM")
}

@Test func handsetAvailability() {
    #expect(BluetoothStatus(["bd_remote": ["scoped_mapping": true]]).scopedMapping)
    #expect(!BluetoothStatus(["bd_remote": ["scoped_mapping": 1]]).scopedMapping)
    #expect(!BluetoothStatus([:]).scopedMapping)
    let slot: Object = ["active":true, "slot":1, "link":["last_seen_s":12], "battery":["percent":72]]
    #expect(Remote(slot)?.linkSummary == "Seen recently")
    #expect(Remote(slot)?.battery == 72)
}

@Test func verifiedHandsetChanges() async throws {
    let api = try fixture("slots.invalid")
    let remotes = try await api.remotes()
    let remote = try #require(remotes.first)
    try await api.removeRadio(remote)
    try await api.removePS3(api.bluetooth())
    try await api.pairRadio { _ in 3 }
    let stale = try #require(Remote(["slot":2,"active":true,"rf_address":"ffff1234","model":"elite"]))
    await #expect(throws: HubError.self) { try await api.removeRadio(stale) }
    await #expect(throws: HubError.self) { try await api.pairRadio { _ in 0 } }
    await #expect(throws: HubError.self) {
        try await api.removePS3(BluetoothStatus(["bd_remote":["addr":"02:00:00:00:00:02"]]))
    }
}

@Test func mappingTransport() async throws {
    let api = try fixture("legacy.invalid")
    let data = try await api.mapperRequest("plugins",slot:0,payload:nil)
    #expect((try JSONSerialization.jsonObject(with:data) as? Object)?["unsupported"] as? Bool == true)
    for route in ["activity","command","rf-mapping-save?slot=1","remote-mapping-save"] {
        await #expect(throws: HubError.invalidAddress) {
            _ = try await api.mapperRequest(route,slot:2,payload:Data("{}".utf8))
        }
    }
}

@Test func statusRejectsReassignedAddress() async throws {
    let client = try fixture("reused.invalid")
    await client.resumeSession(token: "token", unitID: "12345678901234-123456")
    do {
        _ = try await client.status()
        Issue.record("Unexpectedly accepted a different Hub")
    } catch HubError.rejected {}
    #expect(await client.sessionToken() == nil)
}

#if os(macOS)
@Test func macTelevisionWriterUsesFixedLocalRoutes() async throws {
    let client = try fixture("tv-admin.invalid")
    await client.resumeSession(token: "token", unitID: "fixture-TV")
    let requests = [
        ("pair", #"{"id":"apple-tv","host":"tv.invalid","action":"start"}"#, "/api/plugins/pair"),
        ("new", #"{"type":"plugin:apple-tv","plugin":"apple-tv"}"#, "/ir/new-device"),
        ("update", #"{"type":"Combined","plugin":"apple-tv","deviceId":3}"#, "/api/device-save"),
        ("update", #"{"plugin":"apple-tv","expectedPairHost":"tv.invalid","deviceId":8,"hideOnRemote":true,"hideInDevicesTab":true}"#, "/api/device-save")
    ]
    for (operation, payload, path) in requests {
        let receipt = try await client.appleTVEquipment(operation, unit: "fixture-TV", body: Data(payload.utf8))
        let fields = try JSONDecoder().decode([String:String].self, from: receipt)
        #expect(fields["route"] == path)
    }
    let malformed = [
        ("pair", #"{"id":"other","action":"start"}"#), ("update", #"{"plugin":"apple-tv","deviceId":"8"}"#),
        ("new", #"{"type":"plugin:other","plugin":"apple-tv"}"#), ("../activity", "{}")
    ]
    for (operation, payload) in malformed {
        await #expect(throws: HubError.invalidAddress) {
            try await client.appleTVEquipment(operation, unit: "fixture-TV", body: Data(payload.utf8))
        }
    }
}

@Test func macTelevisionWriterRechecksIdentityAndRole() async throws {
    let data = Data(#"{"id":"apple-tv","host":"tv.invalid","action":"start"}"#.utf8)
    for (host, expected) in [
        ("tv-moved.invalid", HubError.rejected("Hub changed. Select the Hub again before continuing.")),
        ("tv-open.invalid", .rejected("Hub changed. Select the Hub again before continuing.")),
        ("tv-user.invalid", .http(403)), ("legacy.invalid", .invalidResponse)
    ] {
        let client = try fixture(host)
        await client.resumeSession(token: "token", unitID: "fixture-TV")
        await #expect(throws: expected) {
            try await client.appleTVEquipment("pair", unit: "fixture-TV", body: data)
        }
        await #expect(throws: expected) {
            try await client.writeEquipmentPlugin("plugins/action", unit: "fixture-TV", payload: Data(#"{"action":"restart","id":"harmony-matter"}"#.utf8))
        }
        #expect(await client.sessionToken() == "token")
    }
    let client = try fixture("tv-admin.invalid")
    await #expect(throws: HubError.unauthorized) {
        try await client.appleTVEquipment("pair", unit: "fixture-TV", body: data)
    }
    await client.resumeSession(token: "token", unitID: "fixture-Other")
    await #expect(throws: HubError.invalidAddress) {
        try await client.appleTVEquipment("pair", unit: "fixture-TV", body: data)
    }
    await client.resumeSession(token: "revoked")
    await #expect(throws: HubError.unauthorized) {
        try await client.appleTVEquipment("pair", unit: "fixture-TV", body: data)
    }
    #expect(await client.sessionToken() == nil)
}
#endif
