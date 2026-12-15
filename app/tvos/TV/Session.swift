import SwiftUI
import AppleHubKit

@MainActor @Observable
final class Session {
    enum Action {
        case start(String), stop, key(String), direct(String, DeviceCommand)
    }
    private(set) var current: ActivityState?
    private(set) var disconnected = false
    private var routing = RemoteMapping()
    private var generation = 0
    var ready: Bool { !busy && !disconnected && (current?.state == 0 || current?.state == 2) }
    var running: Activity? {
        activities.first { current?.state == 2 && $0.id == current?.id }
    }

    func route(_ key: String) -> Command? {
        guard let running else { return nil }
        let group = running.deviceIDs.compactMap { id in devices.first { $0.id == id } }
        return routing.command(for: key, activityID: running.id, devices: group)
    }

    func resetControl() {
        generation += 1
        current = nil
        disconnected = false
        routing = RemoteMapping()
    }

    func monitor() async {
        resetControl()
        guard let api = client else { return }
        while !Task.isCancelled && client === api {
            if !busy { await pollControl() }
            try? await Task.sleep(for: .milliseconds(current?.transitioning == true ? 550 : 3000))
        }
    }

    func pollControl() async {
        guard let api = client, !busy else { return }
        let stamp = generation
        do {
            let needsReload = disconnected
            if needsReload { try await reload(api) }
            let state = try await api.currentActivity()
            guard client === api, !Task.isCancelled, generation == stamp else { return }
            if needsReload || state != current {
                var layout = RemoteMapping()
                if hub?.isAdmin == true {
                    let slots: [Remote]
                    do { slots = try await api.remotes() }
                    catch HubError.http(let code) where [403,404,501].contains(code) { slots = [] }
                    if let slot = slots.first(where: \.hasScreen) ?? slots.first {
                        do { layout = try await api.mapping(slot: slot.id) }
                        catch HubError.http(let code) where [403,404,501].contains(code) {}
                    }
                }
                guard client === api, !Task.isCancelled, generation == stamp else { return }
                routing = layout
            }
            current = state
            disconnected = false
        } catch {
            guard client === api, !Task.isCancelled, generation == stamp else { return }
            if error as? HubError == .unauthorized { handle(error, from: api) }
            else { disconnected = true }
        }
    }

    func perform(_ action: Action, expected: ActivityState?) async {
        guard let api = client, ready, current == expected else { return }
        generation += 1
        let stamp = generation
        busy = true
        defer { if client === api, generation == stamp { busy = false } }
        do {
            switch action {
            case .start(let id):
                guard activities.contains(where: { $0.id == id && id != "-1" }), running?.id != id else { return }
                try await api.start(activityID: id)
                current = nil
            case .stop:
                guard expected?.state == 2 else { return }
                try await api.powerOff()
                current = nil
            case .key(let key):
                guard let command = route(key) else { return }
                try await api.send(mapped: command)
            case .direct(let id, let entry):
                guard devices.contains(where: { $0.id == id && $0.catalog.contains(entry) }) else { return }
                try await api.send(deviceID: id, entry: entry)
            }
            guard client === api else { return }
            if stamp != generation { busy = false; return }
            guard current == nil else { return }
            busy = false
            await pollControl()
        } catch {
            guard client === api else { return }
            busy = false
            if HubError.isUnavailable(error) || error is URLError { disconnected = true }
            handle(error, from: api)
        }
    }

    var client: HubClient?
    var hub: HubStatus?
    var activities: [Activity] = []
    var devices: [Device] = []
    var remotes: [Remote] = []
    var bluetooth: BluetoothStatus?
    var rfError: String?
    var btError: String?
    var message: String?
    var busy = false
    var needsLogin = false
    var address = ""
    var saved: [String]
    private(set) var hasLogin = false
    private var remembered = false
    private var attemptedResume = false
    private let defaults: UserDefaults
    private let keychain: HubKeychain
    private let makeClient: (String) throws -> HubClient

    init(defaults: UserDefaults = .standard,
         keychain: HubKeychain = HubKeychain(service: "com.avias8.harmonyng.tv.hub"),
         makeClient: @escaping (String) throws -> HubClient = { try HubClient(address: $0) }) {
        self.defaults = defaults
        self.keychain = keychain
        self.makeClient = makeClient
        saved = defaults.stringArray(forKey: "hubs") ?? []
    }

    // Only try the explicitly remembered Hub once. Returning to the picker
    // after Switch Hub must not bounce straight back to the dashboard.
    func resumeLastHub() async {
        guard !attemptedResume, !busy, hub == nil, !needsLogin else { return }
        attemptedResume = true
        guard let origin = defaults.string(forKey: "resumeHub"), saved.contains(origin) else { return }
        await connect(origin, automatic: true)
    }

    private var accessGeneration = 0
    func connect(_ input: String, username: String? = nil, password: String = "",
                 remember: Bool = false, automatic: Bool = false, fixture: Bool = false) async {
        guard !busy, client == nil else { return }
        accessGeneration += 1
        busy = true
        defer { busy = false }
        var restoring = false
        var restoredUnit: String?
        do {
            let api = try makeClient(input)
            let origin = api.origin.absoluteString
            address = origin
            if let username {
                try await api.login(username: username, password: password)
            } else if !fixture, let access = try await keychain.candidate(for: api.origin) {
                restoring = true
                restoredUnit = access.unitID
                await api.resumeSession(token: access.token, unitID: access.unitID)
            } else if automatic {
                defaults.removeObject(forKey: "resumeHub")
                return
            }

            let info: HubStatus
            do {
                info = try await api.status(includeLegacyRAM: true)
                let rows = try await api.activities()
                let inventory = try await api.devices()
                activities = rows
                devices = inventory
            } catch {
                // A network outage must not sign out a remembered Hub.
                if username != nil { try? await api.logout() }
                throw error
            }

            if let restoredUnit { keychain.bind(restoredUnit, to: origin) }
            remembered = restoring
            if username != nil && remember && !fixture {
                remembered = await rememberAccess(api, isAdmin: info.isAdmin, unit: info.identity)
                // A rejected temporary grant cannot be used even for this launch.
                if await api.sessionToken() == nil {
                    activities = []
                    devices = []
                    message = HubError.unauthorized.localizedDescription
                    needsLogin = true
                    return
                }
            }
            hasLogin = restoring || username != nil
            client = api
            hub = info
            needsLogin = false
            guard !fixture else { return }
            let recent = [origin] + saved.filter { $0 != origin }
            // Keep remembered Hubs reachable for explicit removal.
            saved = Array(recent.prefix(8)) + recent.dropFirst(8).filter {
                (try? keychain.localAccess($0) != nil) ?? true
            }
            defaults.set(saved, forKey: "hubs")
            defaults.set(remembered ? origin : nil, forKey: "resumeHub")
        } catch HubError.unauthorized {
            if restoring {
                message = HubError.unauthorized.localizedDescription
                clearRejectedAccess()
            }
            if username != nil { message = "Sign-in failed. Check your username and password." }
            needsLogin = true
        } catch { message = HubError.message(for: error) }
    }

    private func rememberAccess(_ api: HubClient, isAdmin: Bool, unit: String?) async -> Bool {
        let origin = api.origin.absoluteString
        do {
            let issued = try await api.createDeviceToken(name: "Harmony-NG · Apple TV", isAdmin: isAdmin)
            do {
                try keychain.save(HubAccess(token: issued.token, id: issued.id, unitID: unit), at: origin)
            } catch {
                do {
                    try await api.revokeDeviceToken(id: issued.id)
                    message = "Signed in once. Keychain couldn’t save access on this Apple TV."
                } catch {
                    message = "Signed in once. Remove the unused Harmony-NG · Apple TV token in the Hub settings."
                }
                return false
            }
            try? await api.logout()
            await api.resumeSession(token: issued.token, unitID: HubBinding.factoryID(unit))
            return true
        } catch HubError.http(let code) where [404, 405, 501].contains(code) {
            if let token = await api.sessionToken() {
                do {
                    try keychain.save(HubAccess(token: token, id: nil, unitID: unit), at: origin)
                    message = "This Hub supports temporary sessions only. Sign in again when the session expires."
                    return true
                } catch {
                    message = "Signed in once. Keychain couldn’t save access on this Apple TV."
                    return false
                }
            }
        } catch HubError.http(409) {
            message = "Signed in once. Check that Hub authentication is enabled and a free access token slot is available."
            return false
        } catch {
            // Creation may have succeeded on the Hub. Do not retry automatically.
        }
        message = "Signed in once. Couldn’t remember this Apple TV. Check your Hub’s access token settings."
        return false
    }

    private func clearRejectedAccess() {
        if defaults.string(forKey: "resumeHub") == address { defaults.removeObject(forKey: "resumeHub") }
        do { try keychain.removeLocal(address) }
        catch { message = HubError.message(for: error) }
    }

    func forget(_ origin: String) async {
        guard !busy else { return }
        busy = true
        defer { busy = false }
        do {
            let access = try keychain.localAccess(origin)
            try keychain.removeLocal(origin)
            saved.removeAll { $0 == origin }
            defaults.set(saved, forKey: "hubs")
            if defaults.string(forKey: "resumeHub") == origin { defaults.removeObject(forKey: "resumeHub") }
            if let access { await revoke(access, at: origin) }
        } catch { message = HubError.message(for: error) }
    }

    private func revoke(_ access: HubAccess, at origin: String) async {
        do {
            let api = try makeClient(origin)
            guard await HubBinding.permits(api.origin, unit: access.unitID) else { throw HubError.invalidAddress }
            await api.resumeSession(token: access.token, unitID: access.unitID)
            if let id = access.id {
                try await api.revokeDeviceToken(id: id)
            } else {
                try await api.logout()
            }
        } catch {
            message = "Sign-in removed from this Apple TV. Couldn’t confirm removal on the Hub. Check its access tokens."
        }
    }

    func signOut() async {
        guard !busy else { return }
        let origin = address
        do {
            let stored = try keychain.localAccess(origin)
            try keychain.removeLocal(origin)
            leave()
            if let stored {
                busy = true
                defer { busy = false }
                await revoke(stored, at: origin)
            }
        } catch { message = HubError.message(for: error) }
    }

    func leave() {
        resetControl()
        let old = client
        accessGeneration += 1
        let stamp = accessGeneration
        if !remembered {
            Task {
                do { try await old?.logout() }
                catch {
                    if stamp == accessGeneration && client == nil && !needsLogin {
                        message = "Signed out here. The Hub didn’t confirm sign-out."
                    }
                }
            }
        }
        defaults.removeObject(forKey: "resumeHub")
        hasLogin = false
        remembered = false
        client = nil
        hub = nil
        activities = []
        devices = []
        savedMessage = nil
        remotes = []
        bluetooth = nil
        rfError = nil
        btError = nil
    }

    func handle(_ error: Error, from api: HubClient) {
        guard client === api, !Task.isCancelled else { return }
        if error as? HubError == .unauthorized {
            if remembered { clearRejectedAccess() }
            leave()
            needsLogin = true
        }
        message = HubError.message(for: error)
    }

    var savedMessage: String?

    private func reload(_ api: HubClient) async throws {
        let updatedActivities = try await api.activities()
        let updatedDevices = try await api.devices()
        guard api === client, !Task.isCancelled else { return }
        activities = updatedActivities
        devices = updatedDevices
    }

    func readPlugins() async throws -> PluginSnapshot {
        guard let api = client, hub?.isAdmin == true else { throw HubError.http(403) }
        do {
            let sample = try await api.pluginSnapshot()
            try Task.checkCancellation()
            guard client === api, hub?.isAdmin == true else { throw CancellationError() }
            return sample
        } catch {
            guard client === api, !Task.isCancelled else { throw CancellationError() }
            if error as? HubError == .unauthorized { handle(error, from: api) }
            throw error
        }
    }

    func refresh() async {
        guard let api = client, !busy else { return }
        busy = true
        defer { busy = false }
        savedMessage = nil
        do { try await reload(api) }
        catch { handle(error, from: api) }
    }

    func save(_ write: (HubClient) async throws -> Void) async -> Bool {
        guard let api = client, hub?.isAdmin == true, !busy else { return false }
        busy = true
        defer { busy = false }
        savedMessage = nil
        do {
            try await write(api)
        } catch {
            handle(error, from: api)
            return false
        }
        // A failed refresh must not offer a second POST for a new activity.
        do {
            try await reload(api)
            savedMessage = "Saved to Hub"
        } catch HubError.unauthorized {
            handle(HubError.unauthorized, from: api)
        } catch {
            message = "Saved to Hub. Refresh to see the latest settings."
        }
        return true
    }

    func loadRemotes(_ api: HubClient) async {
        do {
            let slots = try await api.remotes()
            guard client === api else { return }
            remotes = slots
            rfError = nil
        } catch HubError.unauthorized { handle(HubError.unauthorized, from: api); return }
        catch { if client === api { rfError = HubError.message(for: error) } }
        do {
            let state = try await api.bluetooth()
            guard client === api else { return }
            bluetooth = state
            btError = nil
        } catch HubError.unauthorized { handle(HubError.unauthorized, from: api) }
        catch { if client === api { btError = HubError.message(for: error) } }
    }
}
