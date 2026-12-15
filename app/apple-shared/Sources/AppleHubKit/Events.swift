import Foundation

public struct DeviceState: Equatable, Sendable {
    public let id: String
    public let power, input: String?
    public let removed, available: Bool

    init?(_ json: Object) {
        guard let id = identifier(json["device"]), !id.isEmpty else { return nil }
        self.id = id
        power = json["power"] as? String
        input = json["input"] as? String
        removed = json["removed"] as? Bool == true
        available = json["available"] as? Bool != false
    }
}

/// A snapshot replaces activity, timer and device state together, even after a reconnect.
public enum HubEvent: Sendable, Equatable {
    case snapshot(ActivityState, sleepSeconds: Int?, devices: [DeviceState])
    case activity(ActivityState)
    case timer(activity: String?, seconds: Int?)
    case progress(String)
    case devices([DeviceState])
    case button(slot: Int, name: String, released: Bool)
    case refresh
    case reconnecting

    public init?(data: Data) {
        guard let json = try? JSONSerialization.jsonObject(with: data) as? Object else { return nil }
        self.init(payload: json)
    }

    init?(payload json: Object) {
        switch json["type"] as? String {
        case "snapshot":
            guard let row = json["activity_state"] as? Object, let activity = ActivityState(payload: row) else {
                self = .refresh
                return
            }
            let seconds = activity.remainingSleepSeconds(json["sleep_timer"] as? Object)
            let devices = (json["device_state"] as? [Object] ?? []).compactMap(DeviceState.init)
            self = .snapshot(activity, sleepSeconds: seconds, devices: devices)
        case "activity_state":
            self = ActivityState(payload: json).map(Self.activity) ?? .refresh
        case "sleep_timer":
            guard let active = json["active"] as? Bool else { return nil }
            guard active else { self = .timer(activity: nil, seconds: nil); return }
            guard let id = identifier(json["activity"]),
                  let seconds = ActivityState(id: id, state: 2).remainingSleepSeconds(json) else { return nil }
            self = .timer(activity: id, seconds: seconds)
        case "device_state":
            self = .devices((json["devices"] as? [Object] ?? []).compactMap(DeviceState.init))
        case "activity_progress":
            self = .progress(json["desc"] as? String ?? "")
        case "button":
            let slot = json["slot"] as? Int ?? 0
            guard (1...6).contains(slot) || (slot == 0 && json["source"] as? String == "bt_remote"),
                  let button = json["button"] as? String, !button.isEmpty else { return nil }
            self = .button(slot: slot, name: button, released: json["action"] as? String == "release")
        case "config_changed", "rf_status", "bt_status": self = .refresh
        default: return nil
        }
    }
}

protocol EventConnection: Sendable {
    var statusCode: Int? { get }
    func nextPacket() async throws -> Data
    func ping() async throws
    func close()
}

extension EventConnection {
    // A half-open socket may never deliver a packet or a pong. Close it to wake the receiver.
    func checkHeartbeat(timeout: Duration = .seconds(10)) async throws {
        let deadline = Task {
            try await Task.sleep(for: timeout)
            try Task.checkCancellation()
            close()
        }
        defer { deadline.cancel() }
        try await ping()
    }
}

extension URLSessionWebSocketTask: EventConnection {
    var statusCode: Int? { (response as? HTTPURLResponse)?.statusCode }
    func nextPacket() async throws -> Data {
        switch try await receive() {
        case .string(let string): Data(string.utf8)
        case .data(let data): data
        @unknown default: throw HubError.invalidResponse
        }
    }
    func ping() async throws {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
            sendPing { error in
                if let error { continuation.resume(throwing: error) }
                else { continuation.resume() }
            }
        }
    }
    func close() { cancel(with: .goingAway, reason: nil) }
}

extension HubClient {
    /// Cancel the caller's task to stop. Only read-only status and the socket are re-opened.
    public func observe(_ receive: @Sendable (HubEvent) async -> Void) async throws {
        try await observe(open: {
            let socket = try self.eventSocket()
            socket.resume()
            return socket
        }, backoff: { try await Task.sleep(for: $0) }, receive: receive)
    }

    func observe(open: () throws -> any EventConnection,
                 backoff: (Duration) async throws -> Void,
                 receive: @Sendable (HubEvent) async -> Void) async throws {
        guard !observing else { throw HubError.alreadyObserving }
        observing = true
        defer { observing = false }
        let stamp = generation
        var delay = 1
        var reconnecting = false
        while true {
            try checkObservation(stamp)
            do {
                if reconnecting {
                    _ = try await status()
                    try checkObservation(stamp)
                }
                let connection = try open()
                currentSocket = connection
                defer {
                    connection.close()
                    currentSocket = nil
                }
                do {
                    try await withTaskCancellationHandler {
                        let heartbeat = Task {
                            do {
                                while !Task.isCancelled {
                                    try await Task.sleep(for: .seconds(25))
                                    try await connection.checkHeartbeat()
                                }
                            } catch {
                                if !Task.isCancelled { connection.close() }
                            }
                        }
                        defer { heartbeat.cancel() }
                        while true {
                            let packet = try await connection.nextPacket()
                            try checkObservation(stamp)
                            guard let json = try? JSONSerialization.jsonObject(with: packet) as? Object else { continue }
                            if let expectedUnit, json["type"] as? String == "snapshot",
                               let hub = json["hub"] as? Object, let id = hub["hub_id"] {
                                guard id as? String == expectedUnit else { throw HubError.hubChanged }
                            }
                            guard let event = HubEvent(payload: json) else { continue }
                            delay = 1
                            reconnecting = false
                            await receive(event)
                            try checkObservation(stamp)
                        }
                    } onCancel: { connection.close() }
                } catch {
                    try checkObservation(stamp)
                    if error as? HubError == .hubChanged {
                        clearSession()
                        throw error
                    }
                    if let code = connection.statusCode, code >= 400 {
                        if code == 401 {
                            try rejectAccess()
                            throw HubError.unauthorized
                        }
                        throw HubError.http(code)
                    }
                    throw error
                }
            } catch {
                try Task.checkCancellation()
                let closed = (error as? URLError)?.code == .cancelled
                guard HubError.isUnavailable(error) || closed else { throw error }
                try checkObservation(stamp)
                if !reconnecting {
                    await receive(.reconnecting)
                    try checkObservation(stamp)
                }
                reconnecting = true
                try await backoff(.seconds(delay))
                delay = min(delay * 2, 16)
            }
        }
    }

    private func checkObservation(_ stamp: Int) throws {
        try Task.checkCancellation()
        guard stamp == generation, !disconnected else { throw HubError.sessionReplaced }
    }
}
