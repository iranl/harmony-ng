import SwiftUI

struct SleepTimerView: View {
    let activityID: String
    @Environment(WatchSession.self) private var model
    @State private var state: SleepTimerState = .loading
    @State private var changing = false

    var body: some View {
        List {
            if model.offline {
                RetryConnection()
            } else {
                switch state {
                case .loading:
                    ProgressView("Checking timer…")
                case .unsupported:
                    Text("This Hub’s firmware doesn’t support sleep timers.")
                case .failed:
                    Text("Couldn’t check the timer. Refresh before changing it.")
                    Button("Refresh", systemImage: "arrow.clockwise") { update() }
                case .off, .running:
                    if case .running(let end) = state {
                        VStack(spacing: 3) {
                            Label("Power off in", systemImage: "moon.fill")
                                .font(.footnote.weight(.medium)).foregroundStyle(Color.sky)
                            let now = Date.now
                            Text(timerInterval: now...max(now, end), countsDown: true)
                                .font(.system(.title, design: .rounded, weight: .semibold).monospacedDigit())
                                .lineLimit(1).minimumScaleFactor(0.75)
                                .multilineTextAlignment(.center)
                        }
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 4)
                        .listRowBackground(Color.clear)
                        .accessibilityElement(children: .combine)
                        Button("Cancel timer", systemImage: "xmark.circle.fill", role: .destructive) {
                            update(0)
                        }
                        .tint(.red)
                        .font(.footnote.weight(.semibold))
                    }
                    Section("Turn off " + (model.running?.name ?? "activity") + " after") {
                        ForEach([15, 30, 45, 60, 90, 120, 180, 240], id: \.self) { minutes in
                            Button("\(minutes) min", systemImage: "timer") { update(minutes) }
                                .monospacedDigit()
                        }
                    }
                }
            }
        }
        .disabled(changing || (!model.ready && !model.offline))
        .overlay { if changing { ProgressView() } }
        .watchTitle("Sleep timer")
        .task(id: [model.ready, changing]) {
            // Refresh the time left when the watch wakes or a second remote changes it.
            while model.ready && !changing && !Task.isCancelled {
                let result = await model.sleepTimer(for: activityID)
                guard !Task.isCancelled, !changing else { return }
                state = result
                if state == .unsupported || state == .failed { return }
                try? await Task.sleep(for: .seconds(15))
            }
        }
    }

    private func update(_ minutes: Int? = nil) {
        guard !changing else { return }
        changing = true
        Task {
            state = await model.sleepTimer(for: activityID, minutes: minutes)
            changing = false
        }
    }
}
