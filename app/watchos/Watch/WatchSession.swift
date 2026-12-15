import AppleHubKit
import Foundation
import Observation

enum RemoteTarget: Hashable {
    case activity(String), device(String)
}

enum SleepTimerState: Equatable {
    case loading, off, running(until: Date), unsupported, failed
}

@MainActor @Observable
final class WatchSession {
    let access: HubAccessStore
    private(set) var recent: [String]
    private(set) var origin = ""
    private(set) var needsLogin = false
    private(set) var signedIn = false
    private(set) var remembered = false
    private(set) var busy = false
    private(set) var offline = false
    private(set) var hub: HubStatus?
    private(set) var activities: [Activity] = []
    private(set) var handsets: [AppleHubKit.Remote] = []
    private(set) var bluetooth: BluetoothStatus?
    private(set) var bluetoothLayout = RemoteMapping()
    private(set) var devices: [Device] = []
    private(set) var current: ActivityState?
    private(set) var mapping = RemoteMapping()
    private(set) var active = true
    private(set) var checking = false
    var message: String?
    var openActivity: String?

    private var client: HubClient?
    private var attemptedResume = false
    private var revision = 0
    @ObservationIgnored private var queue = RemoteQueue()

    init(access: HubAccessStore = HubAccessStore()) {
        self.access = access
        recent = access.recent
    }

    var running: Activity? {
        guard current?.state == 2 else { return nil }
        return activities.first { $0.id == current?.id }
    }

    var ready: Bool {
        active && hub != nil && !offline && !checking && !busy && (current?.state == 0 || current?.state == 2)
    }

    func targets(_ target: RemoteTarget) -> [Device] {
        switch target {
        case .device(let id):
            return devices.filter { $0.id == id && !$0.settings.hiddenOnRemote }
        case .activity(let id):
            guard let running, running.id == id else { return [] }
            return running.deviceIDs.compactMap { key in devices.first { $0.id == key } }
        }
    }

    func command(_ key: String, on target: RemoteTarget) -> Command? {
        let group = targets(target)
        switch target {
        case .device:
            guard let device = group.first else { return nil }
            return mapping.deviceCommand(for: key, device: device)
        case .activity(let id):
            guard running?.id == id else { return nil }
            return mapping.command(for: key, activityID: id, devices: group)
        }
    }

    func resume() async {
        guard !attemptedResume, !busy, hub == nil, !needsLogin else { return }
        attemptedResume = true
        if let last = access.last, recent.contains(last) { await connect(last) }
    }

    func connect(_ address: String, login: HubLogin? = nil, remember: Bool = false) async {
        guard !busy, client == nil else { return }
        if let login {
            guard needsLogin, origin == address, login.isComplete else { return }
        }
        accessGeneration += 1
        busy = true
        message = nil
        defer { busy = false }
        var restoring = false
        var restoredUnit: String?
        do {
            let api = try access.client(for: address)
            origin = api.origin.absoluteString
            if let login {
                try await api.login(username: login.username, password: login.password)
            } else if let stored = try await access.keychain.candidate(for: api.origin) {
                restoring = true
                restoredUnit = stored.unitID
                await api.resumeSession(token: stored.token, unitID: stored.unitID)
            }
            let status: HubStatus
            do {
                status = try await api.status(includeLegacyRAM: true)
                try await load(api, admin: status.isAdmin)
            } catch {
                if login != nil { try? await api.logout() }
                throw error
            }

            if let restoredUnit { access.keychain.bind(restoredUnit, to: origin) }
            remembered = restoring
            if remember && login != nil {
                let result = await access.remember(api, admin: status.isAdmin, unit: status.identity)
                if await api.sessionToken() == nil {
                    reset()
                    needsLogin = true
                    message = HubError.unauthorized.localizedDescription
                    return
                }
                remembered = result.saved
                message = result.note
            }
            signedIn = restoring || login != nil
            client = api
            hub = status
            needsLogin = false
            offline = false
            access.record(origin: origin, name: status.name, reopen: !signedIn || remembered)
            recent = access.recent
            openActivity = running?.id
        } catch HubError.unauthorized {
            needsLogin = true
            access.stopReopening(origin)
            if restoring {
                message = HubError.unauthorized.localizedDescription
                do { try access.keychain.removeLocal(origin) }
                catch { message = HubError.message(for: error) }
            } else if login != nil {
                message = "Check your Hub username and password."
            }
        } catch {
            message = Self.explain(error)
        }
    }

    private func load(_ api: HubClient, admin: Bool) async throws {
        let list = try await api.activities()
        let inventory = try await api.devices()
        var slots: [AppleHubKit.Remote] = []
        var layout = RemoteMapping()
        if admin {
            do {
                slots = try await api.remotes()
                if let slot = slots.first(where: \.hasScreen) ?? slots.first {
                    layout = try await api.mapping(slot: slot.id)
                }
            } catch HubError.unauthorized { throw HubError.unauthorized }
            catch HubError.http(let code) where [403, 404, 501].contains(code) {
                // Unavailable on some firmware. Match names in the inventory.
            }
        }
        var bt: BluetoothStatus?
        var btLayout = RemoteMapping()
        if admin {
            do {
                bt = try await api.bluetooth()
                if bt?.paired == true || bt?.hasHandset == true {
                    btLayout = try await api.bluetoothMapping()
                }
            } catch HubError.unauthorized { throw HubError.unauthorized }
            catch { /* Bluetooth inventory is optional on older Hubs. */ }
        }
        let state = try await api.currentActivity()
        bluetooth = bt
        bluetoothLayout = btLayout
        activities = list.filter { !$0.id.isEmpty && $0.id != "-1" }
        handsets = slots
        devices = inventory
        mapping = layout
        update(state)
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
        accessGeneration += 1
        busy = true
        invalidate()
        defer { busy = false }
        do {
            let status = try await api.status(includeLegacyRAM: true)
            try await load(api, admin: status.isAdmin)
            hub = status
            offline = false
            checking = false
        } catch { handle(error, from: api) }
    }

    func choose(_ activity: Activity?) async {
        guard let api = client, ready else { return }
        if let activity {
            guard activities.contains(activity) else { return }
            if running?.id == activity.id {
                openActivity = activity.id
                return
            }
        } else if current?.state != 2 { return }
        accessGeneration += 1
        busy = true
        invalidate()
        defer { busy = false }
        do {
            if let activity { try await api.start(activityID: activity.id) }
            else { try await api.powerOff() }
            let state = try await api.currentActivity()
            update(state)
            openActivity = activity?.id
        } catch { handle(error, from: api) }
    }

    func setActive(_ value: Bool) {
        active = value
        if !value {
            invalidate()
            checking = client != nil
        }
    }

    func sleepTimer(for id: String, minutes: Int? = nil) async -> SleepTimerState {
        guard let api = client, ready, running?.id == id else { return .failed }
        let stamp = revision
        do {
            // Older Hubs cancel the global timer unconditionally. Check its owner first.
            if minutes == 0 {
                guard try await api.sleepTimer(for: id) != nil else { return .off }
                guard !Task.isCancelled, revision == stamp, ready else { return .failed }
            }
            let seconds = try await api.sleepTimer(for: id, minutes: minutes)
            guard revision == stamp else { return .failed }
            guard let seconds else { return .off }
            return .running(until: Date.now.addingTimeInterval(TimeInterval(seconds)))
        } catch HubError.http(let code) where [404, 405, 501].contains(code) {
            return .unsupported
        } catch HubError.http(409) {
            await poll()
        } catch HubError.unauthorized {
            handle(HubError.unauthorized, from: api)
        } catch HubError.http(403) {
            handle(HubError.http(403), from: api)
        } catch {
            // A timer failure should not interrupt the activity or trigger an automatic retry of a write.
        }
        return .failed
    }

    func monitor() async {
        guard let api = client else { return }
        while !Task.isCancelled, active, client === api {
            if !busy { await poll() }
            let delay: Duration = offline ? .seconds(8) : current?.transitioning == true ? .milliseconds(550) : .seconds(4)
            try? await Task.sleep(for: delay)
        }
    }

    func poll() async {
        guard let api = client, active, !busy else { return }
        let stamp = revision
        do {
            let state = try await api.currentActivity()
            guard !Task.isCancelled, client === api, revision == stamp else { return }
            if offline { await refresh(); return }
            update(state)
            offline = false
            checking = false
        } catch {
            guard !Task.isCancelled, client === api, revision == stamp else { return }
            checking = false
            handle(error, from: api, silent: true)
        }
    }

    private func update(_ state: ActivityState) {
        if state != current {
            invalidate()
            current = state
        }
    }

    private func invalidate() {
        revision += 1
        stopKeys()
    }

    func stopKeys() { queue.clear() }

    func tap(_ key: String, on target: RemoteTarget) {
        guard ready, let api = client, let command = command(key, on: target) else { return }
        enqueue(.mapped(command), api: api)
    }

    func tap(_ entry: DeviceCommand, deviceID: String, on target: RemoteTarget) {
        guard ready, let api = client, targets(target).contains(where: {
            $0.id == deviceID && $0.catalog.contains(entry)
        }) else { return }
        enqueue(.direct(deviceID, entry), api: api)
    }

    private func enqueue(_ key: RemoteKey, api: HubClient) {
        queue.push(key, client: api) { [weak self] error in
            self?.handle(error, from: api)
        }
    }

    private var accessGeneration = 0
    func leave() {
        guard !busy else { return }
        let old = client
        let temporary = signedIn && !remembered
        access.stopReopening(origin)
        reset()
        accessGeneration += 1
        let stamp = accessGeneration
        if temporary {
            Task {
                do { try await old?.logout() }
                catch {
                    if stamp == accessGeneration && client == nil && !busy {
                        message = "Signed out here. The Hub didn’t confirm sign-out."
                    }
                }
            }
        }
    }

    func remove(_ address: String, forget: Bool) async {
        guard !busy, client == nil || address == origin else { return }
        accessGeneration += 1
        busy = true
        defer { busy = false }
        let old = client
        let temporary = signedIn && !remembered
        invalidate()
        do {
            message = try await access.revoke(address)
            if temporary {
                do { try await old?.logout() }
                catch { message = "Signed out on this watch. The Hub couldn’t confirm ending the temporary session." }
            }
            if forget { access.removeAddress(address) }
            recent = access.recent
            if address == origin { reset() }
        } catch { message = Self.explain(error) }
    }

    private func reset() {
        invalidate()
        client = nil
        hub = nil
        current = nil
        activities = []
        bluetooth = nil
        bluetoothLayout = RemoteMapping()
        handsets = []
        devices = []
        mapping = RemoteMapping()
        openActivity = nil
        signedIn = false
        remembered = false
        checking = false
        offline = false
        needsLogin = false
    }

    private func handle(_ error: Error, from api: HubClient, silent: Bool = false) {
        guard client === api else { return }
        invalidate()
        if error as? HubError == .unauthorized {
            let stored = remembered
            access.stopReopening(origin)
            reset()
            needsLogin = true
            message = HubError.unauthorized.localizedDescription
            if stored {
                do { try access.keychain.removeLocal(origin) }
                catch { message = HubError.message(for: error) }
            }
        } else {
            if error as? HubError == .http(403) {
                if silent { current = nil }
                if !silent { message = Self.explain(error) }
                return
            }
            if silent || error is URLError || HubError.isUnavailable(error) { offline = true }
            if !silent { message = Self.explain(error) }
        }
    }

    private static func explain(_ error: Error) -> String {
        if let error = error as? HubError {
            if case .rejected = error { return "The Hub couldn’t complete this request." }
            if case .http(429) = error { return "Too many attempts. Wait and try again." }
        }
        return HubError.message(for: error)
    }
}
