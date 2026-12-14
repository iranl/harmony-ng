import Foundation
import Combine
import AppleHubKit

protocol AccessVault {
    func candidate(for url: URL) async throws -> HubAccess?
    func bind(_ unit: String, to origin: String)
    func save(_ grant: HubAccess, at origin: String) throws
    func localAccess(_ origin: String) throws -> HubAccess?
    func removeLocal(_ origin: String) throws
    func read(_ origin: String) throws -> HubAccess?
    func add(_ access: HubAccess, for origin: String) throws
    func remove(_ origin: String) throws
}
extension AccessVault {
    func candidate(for url: URL) async throws -> HubAccess? { try read(url.absoluteString) }
    func bind(_ unit: String, to origin: String) {}
    func save(_ grant: HubAccess, at origin: String) throws { try add(grant, for: origin) }
    func localAccess(_ origin: String) throws -> HubAccess? { try read(origin) }
    func removeLocal(_ origin: String) throws { try remove(origin) }
}
extension HubKeychain: AccessVault {}

enum Panel: String, CaseIterable {
    case activities = "Activities", devices = "Devices", remotes = "Remotes"
}

@MainActor
final class Session: ObservableObject {
    @Published var panel = Panel.activities
    @Published var device: Device?
    @Published private(set) var status: HubStatus?
    @Published private(set) var needsLogin = false
    @Published private(set) var working = false
    @Published private(set) var recent: [String]
    @Published private(set) var activities: [Activity] = []
    @Published private(set) var devices: [Device] = []
    @Published private(set) var remotes: [Remote] = []
    @Published private(set) var bluetooth: BluetoothStatus?
    @Published private(set) var mapping: RemoteMapping?
    @Published private(set) var current: ActivityState?
    @Published private(set) var pairing = false
    @Published var problem: String?
    @Published var offline = false
    private let vault: AccessVault
    @Published private(set) var remembered = false
    @Published private(set) var feedback: String?
    @Published private(set) var bluetoothMap = RemoteMapping()
    private var feedbackTimer: Task<Void, Never>?
    private var client: HubClient?
    private let defaults: UserDefaults
    private let transport: URLSession
    private var sending: Task<Void, Never>?
    private var revision = 0
    private var lastKey: (id: String, command: String, time: ContinuousClock.Instant)?

    init(defaults: UserDefaults = .standard, transport: URLSession = URLSession(configuration: .ephemeral),
         vault: AccessVault = HubKeychain(service: "HarmonyNG.Vision.Hub")) {
        self.vault = vault
        self.defaults = defaults
        self.transport = transport
        recent = defaults.stringArray(forKey: "recent") ?? []
    }

    var origin: String { client?.origin.absoluteString ?? "" }
    var running: Activity? {
        guard current?.state == 2 else { return nil }
        return activities.first { $0.id == current?.id }
    }
    var targets: [Device] {
        if let device { return [device] }
        return running?.deviceIDs.compactMap { id in devices.first { $0.id == id } } ?? []
    }

    func forget(_ address: String) {
        guard !working else { return }
        do {
            if let saved = try vault.localAccess(address) {
                let api = try HubClient(address: address, session: transport)
                try vault.removeLocal(address)
                if origin == address { leave() }
                working = true
                Task {
                    defer { working = false }
                    do {
                        guard await HubBinding.permits(api.origin, unit: saved.unitID) else { throw HubError.invalidAddress }
                        await api.resumeSession(token: saved.token, unitID: saved.unitID)
                        if let id = saved.id { try await api.revokeDeviceToken(id: id) }
                        else { try await api.logout() }
                    } catch { problem = "Removed locally. The Hub didn’t confirm revocation." }
                }
            }
        } catch { problem = HubError.message(for: error); return }
        recent.removeAll { $0 == address }
        defaults.set(recent, forKey: "recent")
    }

    func connect(_ address: String) {
        guard !working, status == nil, !needsLogin else { return }
        remembered = false
        problem = nil
        do {
            client = try HubClient(address: address, session: transport)
            load(restore: true)
        } catch { problem = HubError.message(for: error) }
    }

    func login(_ username: String, _ password: String, remember: Bool = false) {
        guard needsLogin else { return }
        load(credentials: (username, password), remember: remember)
    }

    // Optional capabilities can be missing, but a rejected grant ends the session.
    private func optionalRead<T>(_ read: () async throws -> T) async throws -> T? {
        do { return try await read() }
        catch HubError.unauthorized { throw HubError.unauthorized }
        catch { return nil }
    }

    func load(credentials: (String, String)? = nil, restore: Bool = false, remember: Bool = false) {
        guard let client, !working else { return }
        working = true
        revision += 1
        Task {
            defer { if self.client === client { working = false } }
            do {
                var restoredUnit: String?
                if restore, let grant = try await vault.candidate(for: client.origin) {
                    guard self.client === client else { return }
                    restoredUnit = grant.unitID
                    remembered = true
                    await client.resumeSession(token: grant.token, unitID: grant.unitID)
                }
                if let (name, password) = credentials {
                    try await client.login(username: name, password: password)
                }
                var info = try await client.status(includeLegacyRAM: true)
                let list = try await client.activities()
                let inventory = try await client.devices()
                let state = try await client.currentActivity()
                guard self.client === client else { return }
                if let restoredUnit { vault.bind(restoredUnit, to: origin) }
                if credentials != nil && remember {
                    do {
                        let issued = try await client.createDeviceToken(name: "Harmony-NG · Vision Pro", isAdmin: info.isAdmin)
                        var stored = false
                        do {
                            try vault.save(HubAccess(token: issued.token, id: issued.id, unitID: info.identity), at: origin)
                            stored = true
                        } catch {
                            do {
                                try await client.revokeDeviceToken(id: issued.id)
                                problem = "Signed in once. Keychain couldn’t save this sign-in."
                            } catch {
                                problem = "Remove the unused Vision Pro token in Hub settings."
                            }
                        }
                        if stored {
                            try? await client.logout()
                            await client.resumeSession(token: issued.token, unitID: HubBinding.factoryID(info.identity))
                            remembered = true
                            info = try await client.status(includeLegacyRAM: true)
                        }
                    } catch HubError.unauthorized { throw HubError.unauthorized }
                    catch {
                        if remembered { throw error }
                        problem = "Signed in once. Remembered access unavailable."
                    }
                }
                guard self.client === client else { return }
                activities = list
                devices = inventory
                device = inventory.first { $0.id == device?.id }
                current = state
                offline = false
                needsLogin = false
                status = info
                recent = [origin] + recent.filter { $0 != origin }
                defaults.set(recent, forKey: "recent")
                let slots = try await optionalRead { try await client.remotes() }
                let bt = try await optionalRead { try await client.bluetooth() }
                let btLayout = bt?.paired == true && info.isAdmin ?
                    try await optionalRead { try await client.bluetoothMapping() } : nil
                var layout: RemoteMapping?
                if let slot = slots?.first(where: \.hasScreen) ?? slots?.first {
                    layout = try await optionalRead { try await client.mapping(slot: slot.id) }
                }
                guard self.client === client else { return }
                remotes = slots ?? []
                bluetooth = bt
                bluetoothMap = btLayout ?? RemoteMapping()
                mapping = layout
            } catch {
                guard self.client === client else { return }
                if error as? HubError == .unauthorized {
                    if status != nil || remembered { fail(error, on: client); return }
                    needsLogin = true
                    status = nil
                    if credentials != nil { problem = "Check your Hub username and password." }
                } else {
                    if credentials != nil && !remembered { try? await client.logout() }
                    if self.client === client {
                        if remembered { needsLogin = false }
                        problem = HubError.message(for: error)
                    }
                }
            }
        }
    }

    func leave() {
        let old = remembered ? nil : client
        remembered = false
        bluetoothMap = RemoteMapping()
        feedbackTimer?.cancel()
        feedback = nil
        client = nil
        sending?.cancel()
        sending = nil
        lastKey = nil
        status = nil
        device = nil
        current = nil
        mapping = nil
        activities = []
        devices = []
        bluetooth = nil
        remotes = []
        working = false
        pairing = false
        needsLogin = false
        offline = false
        panel = .activities
        revision += 1
        let stamp = revision
        Task {
            do { try await old?.logout() }
            catch {
                if client == nil && stamp == revision {
                    problem = "Signed out here. The Hub didn’t confirm sign-out."
                }
            }
        }
    }

    private func fail(_ error: Error, on source: HubClient) {
        guard client === source else { return }
        if error as? HubError == .unauthorized {
            let address = origin
            if remembered { try? vault.removeLocal(address) }
            leave()
            client = try? HubClient(address: address, session: transport)
            needsLogin = true
        }
        if HubError.isUnavailable(error) { markOffline() }
        problem = HubError.message(for: error)
    }

    private func markOffline() {
        revision += 1
        sending?.cancel()
        sending = nil
        lastKey = nil
        offline = true
    }

    func monitor() async {
        guard let client else { return }
        while !Task.isCancelled, self.client === client {
            let stamp = revision
            if !working {
                do {
                    let state = try await client.currentActivity()
                    guard self.client === client, !Task.isCancelled else { return }
                    guard stamp == revision else { continue }
                    if offline { load(); continue }
                    if current != state { revision += 1; sending?.cancel() }
                    current = state
                    if panel == .remotes && !pairing {
                        let bt = try await optionalRead { try await client.bluetooth() }
                        if self.client === client && !pairing && !Task.isCancelled { bluetooth = bt }
                    }
                } catch {
                    guard !Task.isCancelled, self.client === client else { return }
                    guard stamp == revision else { continue }
                    if error as? HubError == .unauthorized { fail(error, on: client); return }
                    if error as? HubError == .http(403) {
                        current = nil
                        fail(error, on: client)
                        return
                    }
                    markOffline()
                }
            }
            try? await Task.sleep(for: .milliseconds(current?.transitioning == true ? 550 : 2500))
        }
    }

    func switchActivity(_ activity: Activity?) {
        guard let client, !offline, !working, current?.transitioning != true else { return }
        working = true
        revision += 1
        Task {
            defer { if self.client === client { working = false } }
            do {
                if let activity { try await client.start(activityID: activity.id) }
                else { try await client.powerOff() }
                guard self.client === client else { return }
                device = nil
                let state = try await client.currentActivity()
                if self.client === client { current = state }
            } catch { fail(error, on: client) }
        }
    }

    func send(_ id: String, _ command: String, mapped: Command? = nil, entry: DeviceCommand? = nil) {
        guard let client, !offline, !needsLogin else { return }
        let previous = sending
        let stamp = revision
        let selection = device?.id
        let state = current
        let deadline = ContinuousClock.now.advanced(by: .seconds(1))
        sending = Task {
            await previous?.value
            // Leave room for the Hub's duplicate filter on double taps.
            if let lastKey, lastKey.id == id, lastKey.command == command {
                try? await Task.sleep(until: lastKey.time.advanced(by: .milliseconds(130)), clock: .continuous)
            }
            guard !Task.isCancelled, self.client === client, revision == stamp,
                  device?.id == selection, current == state, .now < deadline else { return }
            lastKey = (id, command, .now)
            do {
                if let mapped { try await client.send(mapped: mapped) }
                else if let entry { try await client.send(deviceID: id, entry: entry) }
                else { try await client.send(deviceID: id, command: command) }
            }
            catch { fail(error, on: client) }
        }
    }

    func rename(activity: Activity?, device item: Device?, to name: String) async -> Bool {
        guard let api = client, !working, !offline, status?.isAdmin == true,
              let identity = status?.identity else { return false }
        working = true
        revision += 1
        defer { if client === api { working = false } }
        do {
            let fresh = try await api.status()
            guard client === api, fresh.identity == identity, fresh.isAdmin else {
                throw HubError.rejected("Hub or permissions changed. Reconnect before editing.")
            }
            if let activity, var draft = activity.settings {
                draft.name = name
                try await api.saveActivity(draft, original: activity)
                let list = try await api.activities()
                guard client === api, list.first(where: { $0.id == activity.id })?.settings == draft else {
                    throw HubError.invalidResponse
                }
                activities = list
            } else if let item {
                var draft = item.settings
                draft.name = name
                try await api.saveDevice(draft, original: item)
                let list = try await api.devices()
                guard client === api, list.first(where: { $0.id == item.id })?.settings == draft else {
                    throw HubError.invalidResponse
                }
                devices = list
                device = list.first { $0.id == device?.id }
            } else { return false }
            return true
        } catch {
            fail(error, on: api)
            return false
        }
    }

    func listen() async {
        guard let api = client else { return }
        while !Task.isCancelled, client === api {
            do {
                let socket = try await api.eventSocket()
                socket.resume()
                defer { socket.cancel(with: .goingAway, reason: nil) }
                try await withTaskCancellationHandler {
                    while !Task.isCancelled {
                        let packet = try await socket.receive()
                        guard client === api, !Task.isCancelled else { return }
                        switch packet {
                        case .data(let data): receive(data)
                        case .string(let text): receive(Data(text.utf8))
                        @unknown default: break
                        }
                    }
                } onCancel: { socket.cancel(with: .goingAway, reason: nil) }
            } catch {
                // HTTP polling remains authoritative on older firmware.
                try? await Task.sleep(for: .seconds(8))
            }
        }
    }

    func receive(_ data: Data) {
        guard let json = try? JSONSerialization.jsonObject(with: data) as? [String:Any],
              json["type"] as? String == "button", json["action"] as? String != "release",
              let key = json["button"] as? String else { return }
        let slot = json["slot"] as? Int ?? 0
        guard slot > 0 || json["source"] as? String == "bt_remote" else { return }
        feedback = (slot > 0 ? "RF \(slot)" : "Bluetooth") + " · " + key
        feedbackTimer?.cancel()
        feedbackTimer = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2))
            if !Task.isCancelled { self?.feedback = nil }
        }
    }

    func pair() {
        guard let client, !offline, !pairing, status?.isAdmin == true, bluetooth?.enabled == true,
              bluetooth?.paired == false, bluetooth?.pairing == false else { return }
        pairing = true
        Task {
            defer { if self.client === client { pairing = false } }
            do {
                try await client.pairPS3()
                for _ in 0..<16 {
                    try await Task.sleep(for: .seconds(1))
                    guard self.client === client else { return }
                    let bt = try await client.bluetooth()
                    guard self.client === client else { return }
                    bluetooth = bt
                    if bt.paired { return }
                }
                problem = "No registration received. Hold START and ENTER and try again."
            } catch HubError.http(404) {
                if self.client === client { problem = "This Hub firmware lacks the PS3 BD input bridge." }
            } catch { fail(error, on: client) }
        }
    }
}
