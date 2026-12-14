import SwiftUI
import AppleHubKit

struct SettingsPane: View {
    let model: Session
    let selection: Selection
    let activity: Activity?
    let device: Device?
    @Binding var dirty: Bool
    @FocusState.Binding var first: Bool
    let finish: () -> Void
    @State private var plan: ActivitySettings
    @State private var equipment: DeviceSettings?
    @State private var discard = false
    @State private var page: Page?

    enum Page: String, Identifiable {
        case devices = "Included devices", start = "Start sequence", stop = "Stop sequence"
        case timing = "Command delays", order = "Display order"
        var id: String { rawValue }
    }

    init(model: Session, selection: Selection, dirty: Binding<Bool>, first: FocusState<Bool>.Binding,
         finish: @escaping () -> Void) {
        self.model = model
        self.selection = selection
        self.finish = finish
        _first = first
        _dirty = dirty
        let activity = model.activities.first { Selection.activity($0.id) == selection }
        let device = model.devices.first { Selection.device($0.id) == selection }
        self.activity = activity
        self.device = device
        let order = min(99, (model.activities.compactMap { $0.settings?.order }.max() ?? 0) + 1)
        _plan = State(initialValue: activity?.settings ?? ActivitySettings(order: order))
        _equipment = State(initialValue: device?.settings)
    }

    private var editable: Bool {
        model.hub?.isAdmin == true && !model.busy && (selection == .create || activity?.settings != nil || device != nil)
    }
    private var name: String { equipment?.name ?? plan.name }
    private var valid: Bool {
        !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && (selection != .create || !plan.deviceIDs.isEmpty)
    }
    private var subtitle: String {
        if let device {
            let count = model.activities.filter { $0.deviceIDs.contains(device.id) }.count
            return [device.type, "\(device.commands.count) commands", count == 1 ? "1 activity" : "\(count) activities"]
                .filter { !$0.isEmpty }.joined(separator: "  ·  ")
        }
        let names = plan.deviceIDs.map { id in model.devices.first { $0.id == id }?.name ?? "Device \(id)" }
        return names.isEmpty ? "Choose the devices this activity uses" : names.joined(separator: "  ·  ")
    }
    private var hero: some View {
        let accent = device == nil ? sky : Color.mint
        let title = name.isEmpty ? (activity?.name ?? (device == nil ? "New activity" : "Device")) : name
        return HStack {
            VStack(alignment: .leading, spacing: 12) {
                Text(title).font(.system(size: 50, weight: .bold)).lineLimit(1).minimumScaleFactor(0.6)
                Text(subtitle).font(.system(size: 27)).foregroundStyle(.white.opacity(0.78)).lineLimit(2)
            }
            Spacer()
            ZStack {
                ForEach(1...4, id: \.self) { i in
                    Circle().stroke(accent.opacity(0.27 / Double(i)), lineWidth: 2)
                        .frame(width: CGFloat(90 + i * 58))
                }
                Image(systemName: device.map { deviceIcon($0.type + title) } ?? activityIcon(title + (activity?.icon ?? "")))
                    .font(.system(size: 74, weight: .medium)).foregroundStyle(accent)
            }.frame(width: 180)
        }
        .padding(.horizontal, 42).frame(height: 172)
        .background(LinearGradient(colors: [accent.opacity(0.08), accent.opacity(0.30)],
                                    startPoint: .leading, endPoint: .trailing))
        .clipShape(RoundedRectangle(cornerRadius: 28))
    }

    var body: some View {
        VStack(spacing: 16) {
            hero
            if activity != nil && activity?.settings == nil {
                Text("The Hub didn’t return the full activity. Refresh before editing.").foregroundStyle(.secondary)
                Spacer()
            } else {
                ScrollView {
                    VStack(spacing: 12) {
                        HStack(spacing: 24) {
                            Label("Name", systemImage: "pencil").font(.system(size: 32, weight: .medium))
                            TextField(device == nil ? "Activity name" : "Device name", text: Binding(get: { name }, set: {
                                if device != nil { equipment?.name = $0 } else { plan.name = $0 }
                            })).autocorrectionDisabled().focused($first).font(.system(size: 32))
                        }.padding(.leading, 30).frame(height: 86)
                        if let settings = Binding($equipment) {
                            deviceRows(settings)
                        } else {
                            setting("Display order", "number", String(plan.order)) { page = .order }
                            setting("Included devices", "square.stack.3d.up", String(plan.deviceIDs.count)) { page = .devices }
                            setting("Start sequence", "arrow.right.to.line", steps(plan.start)) { page = .start }
                            setting("Stop sequence", "arrow.left.to.line", steps(plan.stop)) { page = .stop }
                        }
                    }.padding(18).disabled(!editable)
                }.scrollIndicators(.hidden)
            }
            if dirty {
                HStack(spacing: 32) {
                    if model.busy { ProgressView() }
                    else if !valid { Text("Enter a name" + (selection == .create ? " and choose devices." : ".")).font(.caption) }
                    else { Text("Unsaved changes").font(.callout).foregroundStyle(.secondary) }
                    Spacer()
                    Button("Discard") { discard = true }
                    Button("Save to Hub") { Task { await save() } }.disabled(!valid || !editable)
                }.font(.system(size: 29, weight: .medium)).padding(.horizontal, 22).disabled(model.busy)
            } else if let message = model.savedMessage {
                Label(message, systemImage: "checkmark.circle.fill").foregroundStyle(.mint).font(.callout)
            }
        }
        .onChange(of: plan) { dirty = selection == .create || plan != activity?.settings }
        .onChange(of: equipment) { dirty = equipment != device?.settings }
        .onExitCommand {
            guard !model.busy else { return }
            if dirty { discard = true } else { finish() }
        }
        .alert("Discard unsaved changes?", isPresented: $discard) {
            Button("Keep editing", role: .cancel) {}
            Button("Discard", role: .destructive) { finish() }
        }
        .fullScreenCover(item: $page) { item in
            SetupPage(title: item.rawValue, context: name) {
                switch item {
                case .devices: membership
                case .order:
                    NumberRow(title: "Display order", value: $plan.order, range: 1...99, increment: 1)
                    Text("Lower numbers appear first. Activities with the same number keep their relative order.")
                        .foregroundStyle(.secondary)
                case .start, .stop:
                    SequenceEditor(steps: item == .start ? $plan.start : $plan.stop,
                                   devices: model.devices.filter { plan.deviceIDs.contains($0.id) })
                case .timing:
                    if let settings = Binding($equipment) {
                        NumberRow(title: "Power on", value: settings.warmup, range: 0...120000, increment: 100)
                        NumberRow(title: "Between devices", value: settings.betweenDevices, range: 0...10000, increment: 50)
                        NumberRow(title: "Between commands", value: settings.betweenKeys, range: 0...10000, increment: 50)
                        NumberRow(title: "Repeated command", value: settings.repeatDelay, range: 0...10000, increment: 50)
                    }
                }
            }
        }
    }

    private func steps(_ list: [SequenceStep]) -> String { list.count == 1 ? "1 step" : "\(list.count) steps" }

    private func deviceRows(_ settings: Binding<DeviceSettings>) -> some View {
        Group {
            setting("Power management", "power", settings.alwaysOn.wrappedValue ? "Always on" : "Managed by Hub") {
                settings.alwaysOn.wrappedValue.toggle()
            }
            setting("Command delays", "timer", "Edit timing") { page = .timing }
            setting("Show on remotes", "av.remote", settings.hiddenOnRemote.wrappedValue ? "Off" : "On") {
                settings.hiddenOnRemote.wrappedValue.toggle()
            }
            setting("Show in web Devices tab", "safari", settings.hiddenOnWeb.wrappedValue ? "Off" : "On") {
                settings.hiddenOnWeb.wrappedValue.toggle()
            }
        }
    }

    @ViewBuilder private var membership: some View {
        ForEach(model.devices) { device in
            let included = plan.deviceIDs.contains(device.id)
            let required = included && plan.requiresDevice(device.id)
            Button {
                if included { plan.deviceIDs.removeAll { $0 == device.id } }
                else { plan.deviceIDs.append(device.id) }
            } label: {
                HStack {
                    Label(device.name, systemImage: deviceIcon(device.type))
                    Spacer()
                    if required { Text("Used in sequence").font(.callout) }
                    Image(systemName: included ? "checkmark.circle.fill" : "circle")
                }
            }.buttonStyle(SetupButton(selected: included)).disabled(required)
        }
        if plan.deviceIDs.contains(where: plan.requiresDevice) {
            Text("Remove a device’s start and stop steps before excluding it.").foregroundStyle(.secondary)
        }
    }

    private func save() async {
        guard dirty && valid && editable else { return }
        let title = name.trimmingCharacters(in: .whitespacesAndNewlines)
        let success = await model.save { api in
            if let device, var draft = equipment {
                draft.name = title
                try await api.saveDevice(draft, original: device)
            } else {
                var draft = plan
                draft.name = title
                try await api.saveActivity(draft, original: activity)
            }
        }
        if success { finish() }
    }
}

func setting(_ title: String, _ symbol: String, _ detail: String, action: @escaping () -> Void) -> some View {
    Button(action: action) {
        HStack(spacing: 22) {
            Image(systemName: symbol).frame(width: 46)
            Text(title).lineLimit(1)
            Spacer()
            Text(detail).opacity(0.75).lineLimit(1)
            Image(systemName: "chevron.right").font(.system(size: 20, weight: .bold)).opacity(0.55)
        }
    }.buttonStyle(SetupButton()).accessibilityLabel(title).accessibilityValue(detail)
}
