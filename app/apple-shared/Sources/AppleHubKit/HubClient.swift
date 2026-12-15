import Foundation

public enum HubError: LocalizedError, Equatable {
    case invalidAddress, unauthorized, http(Int), invalidResponse, rejected(String)
    public static let unavailable = "Hub unavailable. Check your connection and try again."

    public static func isUnavailable(_ error: Error) -> Bool {
        if case .http(502...504) = error as? HubError { return true }
        if let url = error as? URLError {
            switch url.code {
            case .notConnectedToInternet, .networkConnectionLost, .timedOut, .cannotFindHost,
                 .cannotConnectToHost, .dnsLookupFailed, .dataNotAllowed:
                return true
            default: break // Preserve specific trust and configuration errors.
            }
        }
        return false
    }

    public static func message(for error: Error) -> String {
        isUnavailable(error) ? unavailable : error.localizedDescription
    }

    public var errorDescription: String? {
        switch self {
        case .invalidAddress: "Enter a Hub host name or IP address, optionally followed by a port."
        case .unauthorized: "Sign in again. Your Hub session ended."
        case .http(403): "Administrator required. Sign in as a Hub administrator to make this change."
        case .http(502...504): Self.unavailable
        case .http(let code): "The Hub returned HTTP \(code)."
        case .invalidResponse: "Unexpected response. Check the Hub address and firmware."
        case .rejected(let reason): reason
        }
    }
}

private final class NoRedirect: NSObject, URLSessionTaskDelegate {
    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping @Sendable (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

/// A session for a single Hub. Use a fresh instance when changing addresses.
public actor HubClient {
    public nonisolated let origin: URL
    private let session: URLSession
    private var token: String?
    private var rejected = false
    private var legacyID: String?
    private var legacyRAM: String?
    private var checkedAccount = false
    private var policy: AccessPolicy?
    public private(set) var issuedLifetimeSeconds: Int?
    private var generation = 0
    private var expectedUnit: String?

    public init(address: String, session: URLSession = URLSession(configuration: .ephemeral)) throws {
        let raw = address.trimmingCharacters(in: .whitespacesAndNewlines)
        guard var parts = URLComponents(string: raw.contains("://") ? raw : "http://" + raw),
              ["http","https"].contains(parts.scheme?.lowercased()), let host = parts.host, !host.isEmpty,
              parts.user == nil, parts.password == nil, parts.query == nil, parts.fragment == nil,
              ["","/"].contains(parts.path), (1...65535).contains(parts.port ?? 8089) else { throw HubError.invalidAddress }
        parts.path = ""
        if parts.port == nil && parts.scheme?.lowercased() == "http" { parts.port = 8089 }
        guard let url = parts.url,
              let canonicalHost = url.host(percentEncoded: false)?.lowercased(),
              canonicalHost.trimmingCharacters(in: CharacterSet(charactersIn: ".")) != URL(string: hubPasswordSite)?.host else { throw HubError.invalidAddress }
        origin = url
        self.session = session
    }

    func request(_ route: String, _ body: [String: Any]? = nil, method: String? = nil) async throws -> Object {
        let stamp = generation
        let signingIn = route == "auth/token"
        guard !rejected || signingIn else { throw HubError.unauthorized }
        let credential = signingIn ? nil : token
        var path = "/api/" + route
        var timeout: TimeInterval = route == "plugins/install" ? 180 : 15
        #if os(macOS)
        // Only this fixed endpoint sits outside /api. The Hub origin and redirect policy never change.
        if route == "ir/new-device" { path = "/ir/new-device" }
        if route == "plugins/pair" { timeout = 25 }
        #endif
        guard let url = URL(string: path, relativeTo: origin) else { throw HubError.invalidAddress }
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: timeout)
        req.httpMethod = method ?? (body == nil ? "GET" : "POST")
        req.httpShouldHandleCookies = false
        if let credential { req.setValue("Bearer " + credential, forHTTPHeaderField: "Authorization") }
        if let body {
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let (data, response) = try await session.data(for: req, delegate: NoRedirect())
        guard stamp == generation else { throw CancellationError() }
        guard let http = response as? HTTPURLResponse else { throw HubError.invalidResponse }
        if http.statusCode == 401 {
            // A delayed response must never invalidate a newer login.
            if let credential, credential == token {
                token = nil
                rejected = true
                generation += 1
                policy = nil
                issuedLifetimeSeconds = nil
            }
            throw HubError.unauthorized
        }
        guard (200...299).contains(http.statusCode) else { throw HubError.http(http.statusCode) }
        guard let json = try? JSONSerialization.jsonObject(with: data) as? Object else { throw HubError.invalidResponse }
        if json["ok"] as? Bool == false || json["success"] as? Bool == false { throw HubError.rejected(json["error"] as? String ?? "Hub rejected the request.") }
        return json
    }

    public func login(username: String, password: String) async throws {
        let cleanUsername = username.trimmingCharacters(in: .whitespacesAndNewlines)
        guard HubLogin.validUsername(cleanUsername) else {
            throw HubError.rejected("Use 1–63 letters, digits or _.@+- for the username.")
        }
        let result = try await request("auth/token", ["username": cleanUsername, "password": password])
        guard let value = result["access_token"] as? String, !value.isEmpty else { throw HubError.invalidResponse }
        resumeSession(token: value)
        if let lifetime = result["expires_in"] as? Int, lifetime > 0 {
            issuedLifetimeSeconds = lifetime
        }
    }
    /// Issue a revocable credential using the signed-in account's permissions.
    public func createDeviceToken(name: String, isAdmin: Bool) async throws -> (id: String, token: String) {
        guard token != nil else { throw HubError.unauthorized }
        let role = isAdmin ? "admin" : "user"
        let result = try await request("auth/tokens", ["name": name, "role": role])
        guard let id = result["id"] as? String, Self.validTokenID(id),
              let value = result["token"] as? String, value.hasPrefix("pat_"), value.utf8.count == 36,
              value.dropFirst(4).allSatisfy({ $0.isHexDigit }),
              result["role"] as? String == role else { throw HubError.invalidResponse }
        return (id, value)
    }

    private static func validTokenID(_ id: String) -> Bool {
        id.hasPrefix("tok_") && id.utf8.count == 12 && id.dropFirst(4).allSatisfy { $0.isHexDigit }
    }

    public func revokeDeviceToken(id: String) async throws {
        guard token != nil else { throw HubError.unauthorized }
        guard Self.validTokenID(id) else { throw HubError.invalidResponse }
        let result = try await request("auth/tokens?id=" + id, method: "DELETE")
        guard result["ok"] as? Bool == true else { throw HubError.invalidResponse }
    }

    public func logout() async throws {
        guard token != nil else { return }
        let stamp = generation
        defer {
            if generation == stamp {
                token = nil
                issuedLifetimeSeconds = nil
                policy = nil
                generation += 1
            }
        }
        guard token?.hasPrefix("pat_") != true else { throw HubError.invalidResponse }
        let response = try await request("auth/logout", [:])
        guard response["ok"] as? Bool == true else { throw HubError.invalidResponse }
    }
    public func status(includeLegacyRAM: Bool = false) async throws -> HubStatus {
        // Probe once for each newly issued or restored credential. Older Hubs omit lifecycle.
        if token != nil && !checkedAccount {
            let account = try await request("auth/me")
            guard account["auth_enabled"] as? Bool == true,
                  account["authenticated"] as? Bool == true else {
                throw HubError.rejected("The Hub didn’t verify this login. Check its sign-in settings.")
            }
            policy = AccessPolicy.read(account["lifecycle"])
            checkedAccount = true
        }
        let json = try await request("status")
        guard let name = json["hub_name"] as? String else { throw HubError.invalidResponse }
        if token != nil && json["auth_enabled"] as? Bool == false {
            throw HubError.rejected("The Hub has sign-in turned off.")
        }
        let admin = json["role"] as? String == "admin"
        var ram = HubStatus.ram(json["mem_total_kb"])
        let identity = MemoryAdvertisement.identity(json["hub_id"] as? String)
        if let expectedUnit, identity != expectedUnit {
            token = nil
            rejected = true
            generation += 1
            throw HubError.rejected("The Hub identity changed. Select your Hub again.")
        }
        if token != nil { expectedUnit = HubBinding.factoryID(identity) }
        let verified = token != nil && checkedAccount
        let stamp = generation
        if verified && ram != "RAM unknown" {
            await HubMemory.shared.confirm(identity, ram)
        } else if let prior = await HubMemory.shared.prior(identity) {
            ram = prior
        }
        guard generation == stamp else { throw CancellationError() }
        if includeLegacyRAM, verified, admin, ram == "RAM unknown", json["mem_total_kb"] == nil {
            if legacyRAM == nil {
                legacyRAM = "RAM unknown"
                legacyID = identity
                do {
                    let details = try await request("system-info")
                    if details["hub_id"] == nil || details["hub_id"] as? String == identity {
                        let reading = HubStatus.ram(details["mem_total_kb"])
                        legacyRAM = reading
                        await HubMemory.shared.confirm(identity, reading)
                    }
                } catch HubError.unauthorized {
                    throw HubError.unauthorized
                } catch {
                    guard stamp == generation else { throw CancellationError() }
                    try Task.checkCancellation()
                    // Missing optional diagnostics must not block the dashboard.
                }
            }
            guard generation == stamp else { throw CancellationError() }
            if legacyID == identity { ram = legacyRAM ?? "RAM unknown" }
        }
        return HubStatus(identity: identity, firmware: json["version"] as? String ?? "Unknown", ramLabel: ram, policy: policy, name: name, isAdmin: admin)
    }
    public func activities() async throws -> [Activity] {
        guard let list = try await request("activities")["activities"] as? [Object] else { throw HubError.invalidResponse }
        return list.compactMap(Activity.init)
    }
    public func devices() async throws -> [Device] {
        guard let list = try await request("inventory")["devices"] as? [Object] else { throw HubError.invalidResponse }
        return list.compactMap(Device.init)
    }
    public func currentActivity() async throws -> ActivityState {
        let json = try await request("activity")
        guard let state = ActivityState(payload: json) else { throw HubError.invalidResponse }
        return state
    }
    public func start(activityID: String) async throws { _ = try await request("activity", ["activity": activityID]) }
    public func powerOff() async throws { _ = try await request("poweroff", [:]) }

    /// Read the Hub's remaining seconds, or set a new duration (zero cancels).
    /// Pin starts to the activity shown by the caller, even if a remote switches it.
    public func sleepTimer(for activityID: String, minutes: Int? = nil) async throws -> Int? {
        guard !activityID.isEmpty, activityID != "-1" else { throw HubError.invalidResponse }
        let result: Object
        if let minutes {
            guard (0...240).contains(minutes) else { throw HubError.invalidResponse }
            result = try await request("sleep-timer", ["activity": activityID, "minutes": minutes])
        } else {
            result = try await request("sleep-timer")
        }
        guard let active = result["active"] as? Bool else { throw HubError.invalidResponse }
        guard active else { return nil }
        guard identifier(result["activity"]) == activityID else { throw HubError.http(409) }
        guard let seconds = result["remainingS"] as? Int, (0...14400).contains(seconds)
        else { throw HubError.invalidResponse }
        return seconds
    }

    public func send(deviceID: String, command: String) async throws {
        _ = try await request("ir-send", ["deviceId": deviceID, "command": command, "live": true])
    }
    public func remotes() async throws -> [Remote] {
        let slots = try await request("rf/status")["slots"] as? [Object] ?? []
        return slots.compactMap(Remote.init)
    }
    public func bluetooth() async throws -> BluetoothStatus { BluetoothStatus(try await request("bt-status")) }
    public func equipmentPlugins(_ path: String, payload: Data? = nil) async throws -> Data {
        let reply: Object
        if let payload {
            guard ["plugins/install","plugins/action","plugins/uninstall"].contains(path),
                  let body = try JSONSerialization.jsonObject(with: payload) as? Object
            else { throw HubError.invalidAddress }
            reply = try await request(path,body)
        } else {
            guard ["plugins","plugins/marketplace","status","system-info"].contains(path) else { throw HubError.invalidAddress }
            reply = try await request(path)
        }
        return try JSONSerialization.data(withJSONObject:reply)
    }

    public func pairRadio(select: @Sendable (Data) -> Int) async throws {
        let generationAtStart = generation
        let slot = select(try JSONSerialization.data(withJSONObject: await request("rf/status")))
        guard (1...6).contains(slot), generationAtStart == generation else {
            throw HubError.rejected("No verified free slot. Check pairing, update status and capacity.")
        }
        try Task.checkCancellation()
        _ = try await request("rf/pair?slot=\(slot)", [:])
    }

    public func removeRadio(_ handset: Remote) async throws {
        let stamp = generation
        let matches = try await remotes().filter { $0.id == handset.id }
        guard stamp == generation, handset.removable, matches.count == 1,
              matches.first?.identity == handset.identity, matches.first?.model == handset.model else {
            throw HubError.rejected("Remote changed. Refresh and try again.")
        }
        try Task.checkCancellation()
        _ = try await request("rf/unpair", ["slot":handset.id])
    }

    public func removePS3(_ prior: BluetoothStatus) async throws {
        let stamp = generation
        let current = try await bluetooth()
        guard stamp == generation, prior.paired, current.paired, !current.pairing,
              let address = prior.bdAddress, address == current.bdAddress else {
            throw HubError.rejected("Bluetooth remote changed. Refresh and try again.")
        }
        try Task.checkCancellation()
        _ = try await request("bt-bd-remote", ["action":"forget"])
    }

    public func pairPS3() async throws { _ = try await request("bt-bd-remote", ["action": "pair"]) }
    public func bluetoothMapping() async throws -> RemoteMapping {
        RemoteMapping(try await request("remote-mapping"))
    }

    public func pluginSummaries() async throws -> [String] {
        try await pluginSnapshot().items.map { $0.name + " · " + $0.state.rawValue }
    }

    public func mapping(slot: Int) async throws -> RemoteMapping {
        RemoteMapping(try await request("rf-mapping?slot=\(slot)"))
    }
}

extension HubClient {
    /// Persist only in secure storage scoped to this exact origin.
    public func sessionToken() -> String? { token }
    public func resumeSession(token: String, unitID: String? = nil) {
        expectedUnit = unitID
        generation += 1
        policy = nil
        legacyID = nil
        legacyRAM = nil
        checkedAccount = false
        issuedLifetimeSeconds = nil
        self.token = token
        rejected = false
    }

    public func eventSocket() throws -> URLSessionWebSocketTask {
        guard !rejected else { throw HubError.unauthorized }
        guard var parts = URLComponents(url: origin, resolvingAgainstBaseURL: false) else { throw HubError.invalidAddress }
        parts.scheme = parts.scheme == "https" ? "wss" : "ws"
        parts.path = "/ws"
        guard let url = parts.url else { throw HubError.invalidAddress }
        var request = URLRequest(url: url)
        request.httpShouldHandleCookies = false
        if let token { request.setValue("Bearer " + token, forHTTPHeaderField: "Authorization") }
        let socket = session.webSocketTask(with: request)
        socket.delegate = NoRedirect()
        return socket
    }

    public func send(deviceID: String, entry: DeviceCommand) async throws {
        var body: Object = ["deviceId": deviceID, "command": entry.name, "live": true]
        body["commandId"] = entry.id
        body["transport"] = entry.transport
        body["plugin"] = entry.plugin
        _ = try await request("ir-send", body)
    }
}

extension HubClient {
    public func send(mapped command: Command) async throws {
        var body: Object = ["deviceId": command.deviceID, "command": command.name, "live": true]
        body["commandId"] = command.commandID
        body["transport"] = command.transport
        body["plugin"] = command.plugin
        _ = try await request("ir-send", body)
    }
}

#if os(macOS)
extension HubClient {
    /// Only the fixed Apple TV operations produced by the local plugin planner.
    /// Verify the selected Hub again before each POST, including the optional hide step.
    public func appleTVEquipment(_ operation: String, unit: String, body: Data?) async throws -> Data {
        guard token?.isEmpty == false else { throw HubError.unauthorized }
        guard MemoryAdvertisement.identity(unit) == unit, expectedUnit == nil || expectedUnit == unit else {
            throw HubError.invalidAddress
        }
        let stamp = generation
        try Task.checkCancellation()
        if body == nil && (operation == "devices" || operation == "plugins") {
            return try JSONSerialization.data(withJSONObject: await request(operation))
        }
        guard let body, let fields = try JSONSerialization.jsonObject(with: body) as? Object else {
            throw HubError.invalidAddress
        }
        let path: String
        switch operation {
        case "pair" where fields["id"] as? String == "apple-tv" &&
            ["start", "pin"].contains(fields["action"] as? String ?? ""):
            path = "plugins/pair"
        case "new" where fields["plugin"] as? String == "apple-tv" &&
            fields["type"] as? String == "plugin:apple-tv":
            path = "ir/new-device"
        case "update" where fields["plugin"] as? String == "apple-tv" &&
            fields["deviceId"] != nil &&
            (fields["type"] as? String == "Combined" ||
             (fields["expectedPairHost"] is String && fields["hideOnRemote"] as? Bool == true &&
              fields["hideInDevicesTab"] as? Bool == true)):
            path = "device-save"
        default: throw HubError.invalidAddress
        }
        try await checkEquipmentAdmin(unit: unit, stamp: stamp)
        return try JSONSerialization.data(withJSONObject: await request(path, fields))
    }

    private func checkEquipmentAdmin(unit: String, stamp: Int) async throws {
        guard token?.isEmpty == false else { throw HubError.unauthorized }
        guard MemoryAdvertisement.identity(unit) == unit, expectedUnit == nil || expectedUnit == unit else {
            throw HubError.invalidAddress
        }
        try Task.checkCancellation()
        struct Identity: Decodable { let auth_enabled: Bool; let role, hub_id: String }
        let status = try await request("status")
        guard let identity = try? JSONDecoder().decode(Identity.self, from: JSONSerialization.data(withJSONObject: status))
        else { throw HubError.invalidResponse }
        guard stamp == generation, token != nil, identity.auth_enabled, identity.hub_id == unit else {
            throw HubError.rejected("Hub changed. Select the Hub again before continuing.")
        }
        guard identity.role == "admin" else { throw HubError.http(403) }
        try Task.checkCancellation()
    }

    public func writeEquipmentPlugin(_ path: String, unit: String, payload: Data) async throws -> Data {
        try await checkEquipmentAdmin(unit: unit, stamp: generation)
        return try await equipmentPlugins(path, payload: payload)
    }

    public func mapperRequest(_ route:String, slot:Int, payload:Data?) async throws -> Data {
        guard (0...6).contains(slot) else { throw HubError.invalidAddress }
        let read = slot == 0 ? "remote-mapping" : "rf-mapping?slot=\(slot)"
        let write = slot == 0 ? "remote-mapping-save" : "rf-mapping-save?slot=\(slot)"
        if let payload {
            guard route == write, let body = try JSONSerialization.jsonObject(with:payload) as? Object
            else { throw HubError.invalidAddress }
            return try JSONSerialization.data(withJSONObject:await request(write,body))
        }
        guard ["status","inventory","activities","bt-status","rf/status","plugins",read].contains(route)
        else { throw HubError.invalidAddress }
        do { return try JSONSerialization.data(withJSONObject:await request(route)) }
        catch HubError.http(404) where route == "plugins" {
            return Data(#"{"plugins":[],"unsupported":true}"#.utf8)
        }
    }

    /// Keep catalog requests on the already authenticated Hub session.
    public func libraryRequest(_ route: String, payload: Data?) async throws -> Data {
        let body: Object?
        switch (route, payload) {
        case ("inventory", nil), ("activities", nil):
            body = nil
        case ("device-save", let data?), ("commands-batch", let data?), ("activity-save", let data?):
            guard let fields = try JSONSerialization.jsonObject(with: data) as? Object else {
                throw HubError.invalidResponse
            }
            body = fields
        default: throw HubError.invalidAddress
        }
        return try JSONSerialization.data(withJSONObject: await request(route, body))
    }
}
#endif
