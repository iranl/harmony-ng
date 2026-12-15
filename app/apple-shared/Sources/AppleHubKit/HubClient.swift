import CoreFoundation
import Foundation

private final class NoRedirect: NSObject, URLSessionTaskDelegate {
    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping @Sendable (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

/// A session for a single Hub. Use a fresh instance when changing addresses.
public actor HubClient {
    public nonisolated let origin: URL
    let accessStore: (any HubAccessStore)?
    var remembered: HubAccess?
    var changingAccess = false
    var disconnected = false
    private let session: URLSession
    private let noRedirect = NoRedirect()
    private var token: String?
    private var rejected = false
    private var legacyID: String?
    private var legacyRAM: HubRAM?
    private var checkedAccount = false
    private var policy: AccessPolicy?
    public private(set) var issuedLifetimeSeconds: Int?
    private(set) var generation = 0
    var currentSocket: (any EventConnection)?
    var observing = false
    private(set) var expectedUnit: String?

    /// When the host application uses a password provider, reserve its website for credentials only.
    public init(address: String, credentialSite: URL? = nil, accessStore: (any HubAccessStore)? = nil,
                session: URLSession = URLSession(configuration: .ephemeral)) throws {
        let raw = address.trimmingCharacters(in: .whitespacesAndNewlines)
        guard var parts = URLComponents(string: raw.contains("://") ? raw : "http://" + raw),
              ["http","https"].contains(parts.scheme?.lowercased()), let host = parts.host, !host.isEmpty,
              parts.user == nil, parts.password == nil, parts.query == nil, parts.fragment == nil,
              ["","/"].contains(parts.path), (1...65535).contains(parts.port ?? 8089) else { throw HubError.invalidAddress }
        parts.path = ""
        if parts.port == nil && parts.scheme?.lowercased() == "http" { parts.port = 8089 }
        guard let url = parts.url,
              let canonicalHost = Self.hostname(url), !canonicalHost.isEmpty else { throw HubError.invalidAddress }
        if let credentialSite {
            guard let reserved = Self.hostname(credentialSite), !reserved.isEmpty, canonicalHost != reserved else {
                throw HubError.invalidAddress
            }
        }
        origin = url
        self.session = session
        self.accessStore = accessStore
    }

    private static func hostname(_ url: URL) -> String? {
        url.host(percentEncoded: false)?.lowercased().trimmingCharacters(in: CharacterSet(charactersIn: "."))
    }

    // JSONSerialization bridges 0 and 1 to Bool. Require real boolean acknowledgements.
    private static func confirmed(_ value: Any?) -> Bool {
        guard let n = value as? NSNumber, CFGetTypeID(n) == CFBooleanGetTypeID() else { return false }
        return n.boolValue
    }

    func request(_ route: String, _ body: [String: Any]? = nil, method: String? = nil) async throws -> Object {
        let stamp = generation
        guard !disconnected else { throw HubError.sessionReplaced }
        let signingIn = route == "auth/token"
        guard !rejected || signingIn else { throw HubError.unauthorized }
        let credential = signingIn ? nil : token
        guard let url = URL(string: "/api/" + route, relativeTo: origin) else { throw HubError.invalidAddress }
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: route == "plugins/install" ? 180 : 15)
        req.httpMethod = method ?? (body == nil ? "GET" : "POST")
        req.httpShouldHandleCookies = false
        if let credential { req.setValue("Bearer " + credential, forHTTPHeaderField: "Authorization") }
        if let body {
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let data: Data, response: URLResponse
        do {
            (data, response) = try await session.data(for: req, delegate: noRedirect)
        } catch {
            guard stamp == generation else { throw HubError.sessionReplaced }
            throw error
        }
        guard stamp == generation else { throw HubError.sessionReplaced }
        guard let http = response as? HTTPURLResponse else { throw HubError.invalidResponse }
        if http.statusCode == 401 {
            // A delayed response must never invalidate a newer login.
            if let credential, credential == token {
                try rejectAccess()
            }
            throw signingIn ? HubError.invalidLogin : HubError.unauthorized
        }
        guard (200...299).contains(http.statusCode) else { throw HubError.response(http.statusCode, data: data, signingIn: signingIn) }
        guard let json = try? JSONSerialization.jsonObject(with: data) as? Object else { throw HubError.invalidResponse }
        if json["ok"] as? Bool == false || json["success"] as? Bool == false { throw HubError.rejected(HubError.message(in: json) ?? "Hub rejected the request.") }
        return json
    }

    func login(username: String, password: String) async throws {
        let cleanUsername = username.trimmingCharacters(in: .whitespacesAndNewlines)
        guard HubLogin.validUsername(cleanUsername) else {
            throw HubError.rejected("Use 1–31 letters, digits or _.@+- for the username.")
        }
        let result = try await request("auth/token", ["username": cleanUsername, "password": password])
        guard let value = result["access_token"] as? String, !value.isEmpty, !value.hasPrefix("pat_") else {
            throw HubError.invalidResponse
        }
        resumeSession(token: value)
        if let lifetime = result["expires_in"] as? Int, lifetime > 0 {
            issuedLifetimeSeconds = lifetime
        }
    }
    /// Issue a revocable credential using the signed-in account's permissions.
    func createDeviceToken(name: String, isAdmin: Bool) async throws -> (id: String, token: String) {
        guard token != nil else { throw HubError.unauthorized }
        let role = isAdmin ? "admin" : "user"
        let result = try await request("auth/tokens", ["name": name, "role": role])
        guard let id = result["id"] as? String, Self.validTokenID(id),
              let value = result["token"] as? String, value.hasPrefix("pat_"), value.utf8.count == 36,
              value.dropFirst(4).allSatisfy({ $0.isHexDigit }),
              result["role"] as? String == role else { throw HubError.invalidResponse }
        return (id, value)
    }

    static func validTokenID(_ id: String) -> Bool {
        id.hasPrefix("tok_") && id.utf8.count == 12 && id.dropFirst(4).allSatisfy { $0.isHexDigit }
    }

    func revokeDeviceToken(id: String) async throws {
        guard token != nil else { throw HubError.unauthorized }
        guard Self.validTokenID(id) else { throw HubError.invalidResponse }
        let result = try await request("auth/tokens?id=" + id, method: "DELETE")
        guard Self.confirmed(result["ok"]) else { throw HubError.invalidResponse }
    }

    func logout() async throws {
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
        guard Self.confirmed(response["ok"]) else { throw HubError.invalidResponse }
    }
    public func status(includeLegacyRAM: Bool = false) async throws -> HubStatus {
        // Probe once for each newly issued or restored credential. Older Hubs omit lifecycle.
        if token != nil && !checkedAccount {
            let account = try await request("auth/me")
            guard Self.confirmed(account["auth_enabled"]), Self.confirmed(account["authenticated"]) else {
                throw HubError.rejected("The Hub didn’t verify this login. Check its sign-in settings.")
            }
            policy = AccessPolicy.read(account["lifecycle"])
            checkedAccount = true
        }
        let json = try await request("status")
        guard let name = json["hub_name"] as? String else { throw HubError.invalidResponse }
        if token != nil, let enabled = json["auth_enabled"], !Self.confirmed(enabled) {
            throw HubError.rejected("The Hub has sign-in turned off.")
        }
        let admin = json["role"] as? String == "admin"
        var ram = HubStatus.ram(json["mem_total_kb"])
        let identity = MemoryAdvertisement.identity(json["hub_id"] as? String)
        if let expectedUnit, identity != expectedUnit {
            clearSession()
            throw HubError.hubChanged
        }
        if token != nil { expectedUnit = HubBinding.factoryID(identity) }
        let verified = token != nil && checkedAccount
        let stamp = generation
        if verified && ram != .unknown {
            await HubMemory.shared.confirm(identity, ram)
        } else if let prior = await HubMemory.shared.prior(identity) {
            ram = prior
        }
        guard generation == stamp else { throw HubError.sessionReplaced }
        if includeLegacyRAM, verified, admin, ram == .unknown, json["mem_total_kb"] == nil {
            if legacyRAM == nil {
                legacyRAM = .unknown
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
                    guard stamp == generation else { throw HubError.sessionReplaced }
                    try Task.checkCancellation()
                    // Missing optional diagnostics must not block the dashboard.
                }
            }
            guard generation == stamp else { throw HubError.sessionReplaced }
            if legacyID == identity { ram = legacyRAM ?? .unknown }
        }
        return HubStatus(identity: identity, firmware: json["version"] as? String ?? "Unknown", memory: ram, policy: policy, name: name, isAdmin: admin)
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
        guard identifier(result["activity"]) == activityID else { throw HubError.activityChanged }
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
            else { throw HubError.unsupportedRoute }
            reply = try await request(path,body)
        } else {
            guard ["plugins","plugins/marketplace","status","system-info"].contains(path) else { throw HubError.unsupportedRoute }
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
        let plugins = try await request("plugins")["plugins"] as? [Object] ?? []
        return plugins.compactMap { item in
            guard let id = item["id"] as? String else { return nil }
            let state = item["enabled"] as? Bool == false ? "Disabled" :
                item["running"] as? Bool == true ? "Running" : "Not running"
            return (item["name"] as? String ?? id) + " · " + state
        }
    }

    public func mapping(slot: Int) async throws -> RemoteMapping {
        RemoteMapping(try await request("rf-mapping?slot=\(slot)"))
    }
}

extension HubClient {
    func rejectAccess() throws {
        let expired = remembered
        let credential = token
        clearSession()
        if let expired, expired.token == credential {
            try accessStore?.forget(expired, at: origin.absoluteString)
        }
    }

    func clearSession() {
        currentSocket?.close()
        generation += 1
        token = nil
        rejected = true
        policy = nil
        legacyID = nil
        legacyRAM = nil
        expectedUnit = nil
        checkedAccount = false
        issuedLifetimeSeconds = nil
        remembered = nil
    }

    func sessionToken() -> String? { token }
    func resumeSession(token: String, unitID: String? = nil) {
        currentSocket?.close()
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

    func eventSocket() throws -> URLSessionWebSocketTask {
        guard !rejected else { throw HubError.unauthorized }
        guard var parts = URLComponents(url: origin, resolvingAgainstBaseURL: false) else { throw HubError.invalidAddress }
        parts.scheme = parts.scheme == "https" ? "wss" : "ws"
        parts.path = "/ws"
        guard let url = parts.url else { throw HubError.invalidAddress }
        var request = URLRequest(url: url)
        request.httpShouldHandleCookies = false
        if let token { request.setValue("Bearer " + token, forHTTPHeaderField: "Authorization") }
        let socket = session.webSocketTask(with: request)
        socket.delegate = noRedirect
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
    public func mapperRequest(_ route:String, slot:Int, payload:Data?) async throws -> Data {
        guard (0...6).contains(slot) else { throw HubError.unsupportedRoute }
        let read = slot == 0 ? "remote-mapping" : "rf-mapping?slot=\(slot)"
        let write = slot == 0 ? "remote-mapping-save" : "rf-mapping-save?slot=\(slot)"
        if let payload {
            guard route == write, let body = try JSONSerialization.jsonObject(with:payload) as? Object
            else { throw HubError.unsupportedRoute }
            return try JSONSerialization.data(withJSONObject:await request(write,body))
        }
        guard ["status","inventory","activities","bt-status","rf/status","plugins",read].contains(route)
        else { throw HubError.unsupportedRoute }
        do { return try JSONSerialization.data(withJSONObject:await request(route)) }
        catch let error as HubError where error.statusCode == 404 && route == "plugins" {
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
        default: throw HubError.unsupportedRoute
        }
        return try JSONSerialization.data(withJSONObject: await request(route, body))
    }
}
#endif
