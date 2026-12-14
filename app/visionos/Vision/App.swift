import SwiftUI
import AppleHubKit

@main
struct HarmonyVision: App {
    @StateObject private var hub = Session()
    var body: some Scene {
        WindowGroup {
            Group {
                if hub.status != nil { Dashboard() }
                else { HubPicker() }
            }
            .environmentObject(hub)
            .frame(minWidth: 940, minHeight: 640)
            .tint(.mint)
            .alert("Harmony-NG", isPresented: Binding(
                get: { hub.problem != nil }, set: { if !$0 { hub.problem = nil } }
            )) { Button("OK") {} } message: { Text(hub.problem ?? "") }
        }
        .defaultSize(width: 1100, height: 740)
        .windowResizability(.contentMinSize)
    }
}

struct Dashboard: View {
    @EnvironmentObject var hub: Session
    @State private var editor: RenameTarget?
    @Environment(\.scenePhase) private var phase

    var body: some View {
        VStack(spacing: 16) {
            HStack {
                Button { hub.leave() } label: {
                    Label("Switch Hubs", systemImage: "chevron.left")
                }
                .disabled(hub.working)
                Spacer()
                VStack {
                    if let policy = hub.status?.policy { Text(policy.detail).font(.caption) }
                    Text(hub.status?.name ?? "").font(.title2.bold())
                    if let feedback = hub.feedback { Label(feedback, systemImage: "av.remote").foregroundStyle(.mint) }
                    Text(hub.status?.ramLabel ?? "RAM unknown").font(.caption).foregroundStyle(.secondary)
                    if hub.offline { Text("Hub unavailable. Reconnecting…").foregroundStyle(.orange) }
                    else { Text(hub.origin).foregroundStyle(.secondary) }
                }.lineLimit(1)
                Spacer()
                if hub.working { ProgressView() }
                Button("Refresh", systemImage: "arrow.clockwise") { hub.load() }
                    .labelStyle(.iconOnly).disabled(hub.working || hub.pairing)
                Button("Power off", systemImage: "power") { hub.switchActivity(nil) }
                    .tint(.red).disabled(hub.working || hub.current?.state != 2)
            }
            HStack(spacing: 22) {
                VStack {
                    Picker("Browse", selection: $hub.panel) {
                        ForEach(Panel.allCases, id: \.self) { Text($0.rawValue) }
                    }.pickerStyle(.segmented)
                    ScrollView {
                        switch hub.panel {
                        case .activities: activities
                        case .devices: devices
                        case .remotes: Handsets()
                        }
                    }
                }
                .frame(maxWidth: .infinity)
                RemotePad().frame(width: 440).frame(maxHeight: .infinity)
                    .background(.regularMaterial, in: .rect(cornerRadius: 36))
            }
        }
        .padding(28)
        .sheet(item: $editor) { target in
            RenameSheet(target: target)
        }
        .task(id: phase) { if phase == .active { await hub.listen() } }
        .task(id: phase) { if phase == .active { await hub.monitor() } }
    }

    @ViewBuilder private var activities: some View {
        if hub.activities.isEmpty {
            ContentUnavailableView("No activities", systemImage: "tv", description: Text("Add activities in the Hub web interface."))
        }
        LazyVGrid(columns: [.init(.flexible(), spacing: 14), .init(.flexible())], spacing: 14) {
            ForEach(hub.activities) { activity in
                let active = hub.running?.id == activity.id
                Button {
                    if active { hub.device = nil }
                    else { hub.switchActivity(activity) }
                } label: {
                    VStack(alignment: .leading, spacing: 14) {
                        HStack {
                            Image(systemName: symbol(activity)).font(.title)
                            Spacer()
                            if active { Image(systemName: "checkmark.circle.fill") }
                        }.foregroundStyle(active ? .mint : .white)
                        Text(activity.name).font(.headline).lineLimit(2).minimumScaleFactor(0.8)
                        Text(active ? "Running" : (activity.deviceIDs.count == 1 ? "1 device" : "\(activity.deviceIDs.count) devices"))
                            .font(.subheadline).foregroundStyle(.secondary)
                    }.padding(18).frame(maxWidth: .infinity, minHeight: 146, alignment: .leading)
                        .background((active ? Color.mint : .white).opacity(active ? 0.22 : 0.09),
                                    in: .rect(cornerRadius: 26))
                        .contentShape(.hoverEffect, .rect(cornerRadius: 26))
                }
                .buttonStyle(.plain).hoverEffect(.highlight)
                .disabled(hub.working || hub.current?.transitioning == true)
                .contextMenu {
                    if hub.status?.isAdmin == true, hub.status?.identity != nil, activity.settings != nil {
                        Button("Rename activity") { editor = RenameTarget(activity: activity, device: nil) }
                    }
                }
            }
        }.padding(8)
    }

    private func symbol(_ item: Activity) -> String {
        let name = (item.icon + item.name).lowercased()
        for (match, icon) in [("music","music.note"),("game","gamecontroller"),("playstation","gamecontroller"),("movie","film"),("disc","opticaldisc"),("radio","radio"),("apple","appletv")] {
            if name.contains(match) { return icon }
        }
        return "tv"
    }

    @ViewBuilder private var devices: some View {
        if hub.devices.isEmpty { ContentUnavailableView("No devices", systemImage: "tv") }
        LazyVStack(spacing: 12) {
            ForEach(hub.devices) { item in
                Button { hub.device = item } label: {
                    HStack {
                        Image(systemName: "av.remote")
                        VStack(alignment: .leading) {
                            Text(item.name).font(.headline)
                            Text(item.type).foregroundStyle(.secondary)
                        }
                        Spacer()
                        if hub.device?.id == item.id { Image(systemName: "checkmark").foregroundStyle(.mint) }
                    }.frame(minHeight: 58)
                }
                .contextMenu {
                    if hub.status?.isAdmin == true, hub.status?.identity != nil {
                        Button("Rename device") { editor = RenameTarget(activity: nil, device: item) }
                    }
                }
            }
        }.padding(8)
    }
}

private struct RenameTarget: Identifiable {
    let id = UUID()
    let activity: Activity?
    let device: Device?
    var name: String { activity?.name ?? device?.name ?? "" }
}

private struct RenameSheet: View {
    let target: RenameTarget
    @EnvironmentObject var hub: Session
    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var failed = false

    var body: some View {
        VStack(spacing: 24) {
            Text(target.name).font(.title)
            TextField("New name", text: $name).textFieldStyle(.roundedBorder)
            if failed { Text("Change unconfirmed. Refresh before trying again.").foregroundStyle(.orange) }
            HStack {
                Button("Cancel") { dismiss() }
                Button("Save name") {
                    Task {
                        if await hub.rename(activity: target.activity, device: target.device, to: name) { dismiss() }
                        else { failed = true }
                    }
                }.buttonStyle(.borderedProminent)
                    .disabled(name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || name == target.name || failed)
            }
        }.disabled(hub.working).padding(44).frame(width: 540)
            .interactiveDismissDisabled(hub.working || name != target.name)
            .onAppear { name = target.name }
    }
}
