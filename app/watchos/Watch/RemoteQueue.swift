import AppleHubKit
import Foundation

enum RemoteKey: Equatable {
    case mapped(Command)
    case direct(String, DeviceCommand)
}

/// Bound fast Crown turns and taps. A delayed request must not play back a
/// backlog of volume changes, or reach a different activity after switching.
@MainActor final class RemoteQueue {
    private var pending: [(RemoteKey, ContinuousClock.Instant)] = []
    private var worker: Task<Void, Never>?
    private var last: (key: RemoteKey, time: ContinuousClock.Instant)?

    func clear() {
        worker?.cancel()
        worker = nil
        pending.removeAll()
        last = nil
    }

    func push(_ key: RemoteKey, client: HubClient, failure: @escaping (Error) -> Void) {
        guard pending.count < 3 else { return }
        pending.append((key, .now))
        guard worker == nil else { return }
        worker = Task {
            while !Task.isCancelled, !pending.isEmpty {
                let (next, time) = pending.removeFirst()
                if let last, last.key == next {
                    try? await Task.sleep(until: last.time.advanced(by: .milliseconds(140)), clock: .continuous)
                }
                guard !Task.isCancelled else { return }
                guard time.duration(to: .now) < .milliseconds(650) else { continue }
                last = (next, .now)
                do {
                    switch next {
                    case .mapped(let command): try await client.send(mapped: command)
                    case .direct(let id, let entry): try await client.send(deviceID: id, entry: entry)
                    }
                } catch {
                    guard !Task.isCancelled else { return }
                    clear()
                    failure(error)
                    return
                }
                guard !Task.isCancelled else { return }
            }
            // A cancelled task can start after clear() has already created a new worker.
            if !Task.isCancelled { worker = nil }
        }
    }
}
