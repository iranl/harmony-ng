import SwiftUI
import AppleHubKit

struct SetupPage<Content: View>: View {
    let title: String
    let context: String
    @ViewBuilder var content: () -> Content
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        VStack(alignment: .leading, spacing: 48) {
            HStack {
                VStack(alignment: .leading, spacing: 8) {
                    Text(context).font(.callout).foregroundStyle(sky).lineLimit(1)
                    Text(title).font(.title)
                }
                Spacer()
                Button("Done") { dismiss() }
            }
            ScrollView {
                VStack(alignment: .leading, spacing: 28) { content() }.padding(30)
            }
        }
        .frame(width: 1280)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Color(red: 0.035, green: 0.075, blue: 0.135).ignoresSafeArea())
        .onExitCommand { dismiss() }
    }
}

struct NumberRow: View {
    let title: String
    @Binding var value: Int
    let range: ClosedRange<Int>
    let increment: Int
    var body: some View {
        HStack(spacing: 28) {
            Text(title).font(.headline)
            Spacer()
            adjust(-10)
            adjust(-1)
            Text("\(value)" + (increment == 1 ? "" : " ms")).monospacedDigit().frame(width: 226)
            adjust(1)
            adjust(10)
        }
    }
    private func adjust(_ scale: Int) -> some View {
        let amount = increment * scale
        let next = min(range.upperBound, max(range.lowerBound, value + amount))
        return Button((amount > 0 ? "+" : "") + String(amount)) { value = next }
            .font(.system(size: 26, weight: .medium)).disabled(next == value)
    }
}

struct SequenceEditor: View {
    @Binding var steps: [SequenceStep]
    let devices: [Device]
    @State private var adding = false
    @State private var device: Device?
    @State private var failure: String?

    private func label(_ step: SequenceStep) -> String {
        if step.type == "Delay" { return "Wait \(step.delay ?? 1000) ms" }
        if step.type == "Switched" { return "Activity switched" }
        let name = devices.first { $0.id == step.deviceID }?.name ?? step.deviceID
        let delay = (step.delay ?? 0) > 0 ? "  +  \(step.delay ?? 0) ms" : ""
        return name + "  ·  " + step.command + delay
    }

    var body: some View {
        HStack(spacing: 34) {
            Button("Add command", systemImage: "plus") { adding = true }
                .disabled(!devices.contains { !$0.commands.isEmpty })
            Menu("Add delay", systemImage: "timer") {
                ForEach([100, 250, 500, 1000, 1500, 2000, 3000, 5000, 10000], id: \.self) { ms in
                    Button("\(ms) ms") { append { try SequenceStep(delay: ms) } }
                }
            }
        }
        .fullScreenCover(isPresented: $adding) {
            SetupPage(title: device?.name ?? "Choose a device", context: "Add command") {
                if let device {
                    Button("Change device") { self.device = nil }
                    LazyVGrid(columns: [.init(), .init()], spacing: 18) {
                        ForEach(Array(device.commands.enumerated()), id: \.offset) { _, command in
                            Button {
                                append { try SequenceStep(deviceID: device.id, command: command) }
                                adding = false
                            } label: { Text(command).frame(maxWidth: .infinity).lineLimit(1) }
                            .buttonStyle(SetupButton())
                        }
                    }
                } else {
                    ForEach(devices.filter { !$0.commands.isEmpty }) { item in
                        setting(item.name, deviceIcon(item.type), "\(item.commands.count) commands") { device = item }
                    }
                }
            }
        }
        .onChange(of: adding) { if !adding { device = nil } }
        if let failure { Text(failure) }
        if steps.isEmpty {
            Text(devices.isEmpty ? "Include a device before adding commands." : "No steps yet. Adding a command won’t run it.")
                .foregroundStyle(.secondary)
        }
        ForEach(Array(steps.enumerated()), id: \.offset) { index, step in
            HStack(spacing: 30) {
                Text("\(index + 1)").monospacedDigit().foregroundStyle(sky)
                Text(label(step)).lineLimit(2).minimumScaleFactor(0.75)
                Spacer()
                Button { steps.swapAt(index, index - 1) } label: { Image(systemName: "arrow.up") }
                    .accessibilityLabel("Move earlier").disabled(index == 0)
                Button { steps.swapAt(index, index + 1) } label: { Image(systemName: "arrow.down") }
                    .accessibilityLabel("Move later").disabled(index == steps.count - 1)
                Button { steps.remove(at: index) } label: { Image(systemName: "minus.circle") }
                    .accessibilityLabel("Remove step")
            }
        }
    }

    private func append(_ make: () throws -> SequenceStep) {
        do { steps.append(try make()) } catch { failure = error.localizedDescription }
    }
}
