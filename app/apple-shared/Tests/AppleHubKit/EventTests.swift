import Foundation
import Testing
@testable import AppleHubKit

private let snapshot = #"{"type":"snapshot","activity_state":{"activity":"2","state":2},"sleep_timer":{"active":true,"activity":2,"remainingS":300},"device_state":[{"device":"1","power":"on"}]}"#

@Test func snapshotsAndLiveButtons() throws {
    func event(_ json: String) -> HubEvent? { HubEvent(data: Data(json.utf8)) }
    guard case let .snapshot(activity, seconds, devices) = event(snapshot) else {
        Issue.record("Missing snapshot")
        return
    }
    #expect(activity == ActivityState(id: "2", state: 2))
    #expect(seconds == 300)
    #expect(devices.first?.id == "1")
    #expect(devices.first?.power == "on")
    let staleTimer = snapshot.replacingOccurrences(of: #""activity":2"#, with: #""activity":3"#)
    #expect(event(staleTimer) == .snapshot(activity, sleepSeconds: nil, devices: devices))
    #expect(event(#"{"type":"snapshot","sleep_timer":{"active":false}}"#) == .refresh)
    #expect(event(#"{"type":"button","slot":2,"button":"Ha2","action":"release"}"#) ==
        .button(slot: 2, name: "Ha2", released: true))
    #expect(event(#"{"type":"button","source":"bt_remote","button":"Play"}"#) ==
        .button(slot: 0, name: "Play", released: false))
    #expect(event(#"{"type":"sleep_timer","active":false}"#) == .timer(activity: nil, seconds: nil))
    #expect(event(#"{"type":"sleep_timer","active":true,"activity":1,"remainingS":-50}"#) == nil)
    #expect(event(#"{"type":"button","slot":99,"button":"Down"}"#) == nil)
    #expect(event("unreadable") == nil)
}

private final class SocketFixture: EventConnection, @unchecked Sendable {
    let statusCode: Int?
    private let lock = NSLock()
    private var packet: String?
    private var stopped = false
    var closed: Bool { lock.withLock { stopped } }
    init(_ packet: String? = nil, code: Int = 101) {
        self.packet = packet
        statusCode = code
    }
    func nextPacket() async throws -> Data {
        try lock.withLock {
            guard let packet else { throw URLError(.networkConnectionLost) }
            self.packet = nil
            return Data(packet.utf8)
        }
    }
    func ping() async throws {}
    func close() { lock.withLock { stopped = true } }
}

private actor Recorder {
    private(set) var events: [HubEvent] = []
    func received(_ event: HubEvent) { events.append(event) }
}

@Test func readOnlyReconnectAndHubSwitch() async throws {
    let client = try fixture()
    await client.resumeSession(token: "token")
    let first = SocketFixture(#"{"type":"activity_state","activity":1,"state":2}"#)
    let second = SocketFixture(snapshot)
    let log = Recorder()
    await #expect(throws: HubError.sessionReplaced) {
        try await client.observe(open: {
            if second.closed { throw HubError.invalidResponse }
            return first.closed ? second : first
        }, backoff: { seconds in
            #expect(seconds == .seconds(1))
        }, receive: { event in
            await log.received(event)
            if case .snapshot = event { await client.disconnect() }
        })
    }
    #expect(first.closed && second.closed)
    let secondState = try #require(HubEvent(data: Data(snapshot.utf8)))
    let events = await log.events
    #expect(events == [.activity(ActivityState(id: "1", state: 2)), .reconnecting, secondState])
    #expect(await client.sessionToken() == nil)
}

@Test func rejectedHandshakeDoesNotReconnect() async throws {
    for code in [401, 403, 429] {
        let client = try fixture()
        await client.resumeSession(token: "token")
        let socket = SocketFixture(code: code)
        let expected: HubError = code == 401 ? .unauthorized : .http(code)
        await #expect(throws: expected) {
            try await client.observe(open: { socket }, backoff: { _ in
                throw HubError.invalidResponse
            }, receive: { _ in Issue.record("Unexpected retry") })
        }
        #expect(socket.closed)
        #expect(await client.sessionToken() == (code == 401 ? nil : "token"))
    }
}

@Test func disconnectDuringReconnectNotificationSkipsBackoff() async throws {
    let client = try fixture()
    await #expect(throws: HubError.sessionReplaced) {
        try await client.observe(open: { SocketFixture() }, backoff: { _ in
            throw HubError.invalidResponse
        }, receive: { event in
            #expect(event == .reconnecting)
            await client.disconnect()
        })
    }
}

private final class SilentSocket: EventConnection, @unchecked Sendable {
    var statusCode: Int? { 101 }
    private let lock = NSLock()
    private var stopped = false
    var closed: Bool { lock.withLock { stopped } }
    func close() { lock.withLock { stopped = true } }
    func nextPacket() async throws -> Data { throw HubError.invalidResponse }
    func ping() async throws {
        for _ in 0..<200 where !closed { try await Task.sleep(for: .milliseconds(5)) }
        if closed { throw URLError(.networkConnectionLost) }
    }
}

@Test func silentConnectionIsClosedAfterMissedHeartbeat() async throws {
    let socket = SilentSocket()
    await #expect(throws: URLError.self) {
        try await socket.checkHeartbeat(timeout: .milliseconds(10))
    }
    #expect(socket.closed)
}

@Test func conflictingHubSnapshotCannotPublishActivityOrRetry() async throws {
    let client = try fixture()
    await client.resumeSession(token: "token", unitID: "12345678901234-123456")
    let packet = snapshot.replacingOccurrences(of: #""type":"snapshot""#,
        with: #""type":"snapshot","hub":{"hub_id":"12345678901234-999999"}"#)
    let socket = SocketFixture(packet)
    await #expect(throws: HubError.hubChanged) {
        try await client.observe(open: { socket }, backoff: { _ in
            throw HubError.invalidResponse
        }, receive: { _ in Issue.record("Received an event from a different Hub") })
    }
    #expect(socket.closed)
    #expect(await client.sessionToken() == nil)
}

@Test func olderSnapshotWithoutHubInfoStillRestoresState() async throws {
    let client = try fixture()
    await client.resumeSession(token: "token", unitID: "12345678901234-123456")
    let socket = SocketFixture(snapshot)
    let log = Recorder()
    await #expect(throws: HubError.sessionReplaced) {
        try await client.observe(open: { socket }, backoff: { _ in
            throw HubError.invalidResponse
        }, receive: { event in
            await log.received(event)
            await client.disconnect()
        })
    }
    let expected = try #require(HubEvent(data: Data(snapshot.utf8)))
    #expect(await log.events == [expected])
}
