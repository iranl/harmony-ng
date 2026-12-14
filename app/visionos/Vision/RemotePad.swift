import SwiftUI
import AppleHubKit

struct RemotePad: View {
    @EnvironmentObject var hub: Session
    @State private var showingCommands = false

    var body: some View {
        if hub.current?.transitioning == true {
            ProgressView(hub.current?.state == 1 ? "Starting activity…" : "Powering off…")
        } else if hub.device == nil && hub.running == nil {
            ContentUnavailableView("Everything’s off", systemImage: "power",
                description: Text("Start an activity or select a device to open its remote."))
        } else {
            ScrollView {
                VStack(spacing: 14) {
                    HStack {
                        Text(hub.device?.name ?? hub.running?.name ?? "").font(.title2.bold())
                            .lineLimit(2)
                        Spacer()
                        if hub.device != nil {
                            Button(hub.running == nil ? "Close" : "Activity") { hub.device = nil }
                        }
                    }.frame(minHeight: 52)
                    HStack {
                        key("Rewind", "backward.fill")
                        key("Pause", "pause.fill")
                        key("Play", "play.fill")
                        key("Stop", "stop.fill")
                        key("FastForward", "forward.fill", "Fast forward")
                    }
                    HStack(spacing: 20) {
                        VStack(spacing: 14) {
                            key("VolumeUp", "plus", "Volume up")
                            key("Mute", "speaker.slash.fill")
                            key("VolumeDown", "minus", "Volume down")
                        }
                        VStack(spacing: 10) {
                            key("DirectionUp", "chevron.up", "Up")
                            HStack(spacing: 10) {
                                key("DirectionLeft", "chevron.left", "Left")
                                key("Select", "", "OK")
                                key("DirectionRight", "chevron.right", "Right")
                            }
                            key("DirectionDown", "chevron.down", "Down")
                        }
                        VStack(spacing: 14) {
                            key("ChannelUp", "chevron.up.2", "Channel up")
                            key("Guide", "list.bullet.rectangle")
                            key("ChannelDown", "chevron.down.2", "Channel down")
                        }
                    }
                    HStack(spacing: 22) {
                        key("Back", "arrow.uturn.backward")
                        key("Home", "house.fill")
                        key("Menu", "line.3.horizontal")
                        key("Exit", "rectangle.portrait.and.arrow.right")
                    }
                    Button("All commands", systemImage: "square.grid.2x2") { showingCommands = true }
                        .disabled(hub.targets.isEmpty)
                }
                .disabled(hub.working || hub.offline)
                .padding(22)
            }
            .sheet(isPresented: $showingCommands) { Commands() }
        }
    }

    private func key(_ name: String, _ icon: String, _ label: String? = nil) -> some View {
        let map = hub.mapping ?? RemoteMapping()
        let command: Command?
        if let device = hub.device { command = map.deviceCommand(for: name, device: device) }
        else { command = map.command(for: name, activityID: hub.running?.id, devices: hub.targets) }
        return Button {
            if let command { hub.send(command.deviceID, command.name, mapped: command) }
        } label: {
            Group {
                if icon.isEmpty { Text("OK").bold().foregroundStyle(.mint) }
                else { Image(systemName: icon).font(.title3) }
            }.frame(width: 60, height: 60).background(.white.opacity(0.12), in: Circle()).contentShape(Circle())
        }
        .buttonStyle(.plain).hoverEffect(.highlight)
        .accessibilityLabel(label ?? name)
        .help(label ?? name)
        .disabled(command == nil)
    }
}

private struct Commands: View {
    @EnvironmentObject var hub: Session
    @Environment(\.dismiss) var dismiss
    @State private var search = ""

    var body: some View {
        NavigationStack {
            List {
                ForEach(hub.targets) { device in
                    Section(device.name) {
                        ForEach(Array(device.catalog.enumerated()).filter {
                            search.isEmpty || $0.element.name.localizedCaseInsensitiveContains(search)
                        }, id: \.offset) { _, entry in
                            Button([entry.label ?? entry.name, entry.plugin ?? entry.transport].compactMap { $0 }.joined(separator: " · ")) {
                                hub.send(device.id, entry.name, entry: entry)
                            }
                        }
                    }
                }
            }
            .disabled(hub.offline || hub.working)
            .searchable(text: $search, prompt: "Find a command")
            .navigationTitle("All commands")
            .toolbar { Button("Done") { dismiss() } }
        }.frame(width: 580, height: 580)
    }
}
