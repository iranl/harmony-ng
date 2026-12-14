import SwiftUI
import AppleHubKit

enum SectionTab: String, CaseIterable {
    case control = "Control", activities = "Activities", devices = "Devices", remotes = "Remotes"
}

enum Selection: Hashable {
    case activity(String), device(String), create
}

struct Dashboard: View {
    let hub: HubStatus
    @Environment(Session.self) var model
    @State private var tab = SectionTab.control
    @State private var selected: Selection?
    @State private var dirty = false
    @State private var initialized = false
    @State private var revision = 0
    @FocusState private var row: Selection?
    @FocusState private var firstSetting: Bool

    private var initial: Selection? {
        switch tab {
        case .activities: model.activities.first.map { .activity($0.id) }
        case .devices: model.devices.first.map { .device($0.id) }
        case .control, .remotes: nil
        }
    }

    private func show(_ section: SectionTab) {
        tab = section
        selected = initial
        model.savedMessage = nil
        row = selected
    }

    var body: some View {
        VStack(spacing: 44) {
            header.disabled(dirty || model.busy)
            if tab == .control {
                LivingRoom().id(revision)
            } else if tab == .remotes {
                Handsets()
                    .frame(maxHeight: .infinity)
                    .task { if hub.isAdmin, let api = model.client { await model.loadRemotes(api) } }
            } else {
                HStack(alignment: .top, spacing: 62) {
                    sidebar.disabled(dirty || model.busy)
                    Group {
                        if let selection = selected ?? initial {
                            SettingsPane(model: model, selection: selection, dirty: $dirty, first: $firstSetting) {
                                dirty = false
                                revision += 1
                                if selection == .create { selected = initial }
                                row = selected ?? initial
                            }
                            .id(selection)
                            .id(revision)
                        } else {
                            ContentUnavailableView(tab == .activities ? "No activities" : "No devices",
                                systemImage: tab == .activities ? "square.stack.3d.up" : "tv",
                                description: Text(tab == .activities && !model.devices.isEmpty && hub.isAdmin
                                    ? "Select New activity to get started." : "Add devices in Harmony-NG Setup, then refresh."))
                        }
                    }.frame(maxWidth: .infinity, maxHeight: .infinity).focusSection()
                }
            }
        }
        .padding(.horizontal, 16)
        .onAppear {
            guard !initialized else { return }
            initialized = true
            #if DEBUG
            let args = ProcessInfo.processInfo.arguments
            if args.contains("-fixture") {
                tab = SectionTab.allCases.first { args.contains($0.rawValue) } ?? .activities
            }
            #endif
            selected = initial
            row = selected
        }
        .onChange(of: row) { _, value in
            guard let value, !dirty, value != .create else { return }
            if selected != value { model.savedMessage = nil }
            selected = value
        }
    }

    private var header: some View {
        HStack(spacing: 20) {
            Image("Mark").resizable().frame(width: 84, height: 84).clipShape(.circle)
            VStack(alignment: .leading, spacing: 4) {
                Text(hub.name).font(.system(size: 34, weight: .semibold)).lineLimit(1)
                Text(hub.ramLabel).font(.caption).foregroundStyle(.secondary)
                if let policy = hub.policy { Text(policy.detail).font(.system(size: 20)).foregroundStyle(.secondary) }
                Label(hub.isAdmin ? "Hub setup" : "View only", systemImage: hub.isAdmin ? "slider.horizontal.3" : "lock")
                    .font(.system(size: 24, weight: .medium)).foregroundStyle(sky)
            }.frame(maxWidth: .infinity, alignment: .leading)
            HStack(spacing: 6) {
                ForEach(SectionTab.allCases, id: \.self) { item in
                    Button(item.rawValue) { show(item) }
                        .buttonStyle(SetupButton(selected: item == tab, compact: true))
                }
            }.fixedSize(horizontal: true, vertical: false).padding(7).background(.white.opacity(0.065), in: Capsule())
            HStack(spacing: 22) {
                if tab != .remotes {
                    Button {
                        Task {
                            await model.refresh()
                            revision += 1
                            selected = initial
                        }
                    } label: { Image(systemName: "arrow.clockwise") }.accessibilityLabel("Refresh")
                }
                Button("Switch Hub") { model.leave() }
                if model.hasLogin {
                    Button { Task { await model.signOut() } } label: {
                        Label("Sign Out", systemImage: "rectangle.portrait.and.arrow.right")
                            .labelStyle(.iconOnly)
                    }.accessibilityLabel("Sign Out")
                }
            }.font(.system(size: 28)).frame(maxWidth: .infinity, alignment: .trailing)
        }.focusSection()
    }

    private var sidebar: some View {
        VStack(alignment: .leading, spacing: 20) {
            HStack {
                Text(tab.rawValue).font(.system(size: 46, weight: .bold))
                Spacer()
                Text("\(tab == .activities ? model.activities.count : model.devices.count)")
                    .font(.system(size: 28, weight: .semibold)).foregroundStyle(.secondary)
            }.padding(.horizontal, 16)
            ScrollView {
                VStack(spacing: 13) {
                    if tab == .activities {
                        ForEach(model.activities) { item in
                            entry(.activity(item.id), item.name, activityIcon(item.name + item.icon))
                        }
                    } else {
                        ForEach(model.devices) { item in
                            entry(.device(item.id), item.name, deviceIcon(item.type + item.name))
                        }
                    }
                }.padding(14)
            }.scrollIndicators(.hidden)
                .mask(LinearGradient(stops: [.init(color: .white, location: 0.94), .init(color: .clear, location: 1)],
                                     startPoint: .top, endPoint: .bottom))
            if tab == .activities && hub.isAdmin && !model.devices.isEmpty {
                Button {
                    selected = .create
                    dirty = true
                    model.savedMessage = nil
                    firstSetting = true
                } label: {
                    Label("New activity", systemImage: "plus").frame(maxWidth: .infinity)
                }.buttonStyle(SetupButton(selected: selected == .create))
                .padding(.horizontal, 14)
            }
        }.frame(width: 555).focusSection()
    }

    private func entry(_ target: Selection, _ name: String, _ symbol: String) -> some View {
        Button {
            selected = target
            if hub.isAdmin { firstSetting = true }
        } label: {
            HStack(spacing: 20) {
                Image(systemName: symbol).frame(width: 52)
                Text(name).lineLimit(1).minimumScaleFactor(0.75)
                Spacer()
                Image(systemName: "chevron.right").font(.system(size: 20, weight: .bold)).opacity(0.65)
            }
        }
        .buttonStyle(SetupButton(selected: selected == target))
        .focused($row, equals: target)
        .accessibilityLabel(name)
    }
}

struct SetupButton: ButtonStyle {
    var selected = false
    var compact = false
    @Environment(\.isFocused) private var focused
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: compact ? 29 : 32, weight: .medium))
            .padding(.horizontal, compact ? 32 : 24).frame(height: compact ? 66 : 86)
            .foregroundStyle(focused ? Color.black : selected ? sky : .white)
            .background(focused ? Color.white : selected ? sky.opacity(0.18) : .white.opacity(compact ? 0 : 0.065),
                        in: RoundedRectangle(cornerRadius: compact ? 38 : 19))
            .scaleEffect(configuration.isPressed ? 0.97 : focused ? 1.025 : 1)
            .animation(.easeOut(duration: 0.16), value: focused)
    }
}

func activityIcon(_ name: String) -> String {
    for (key, symbol) in [("game","gamecontroller.fill"),("music","music.note"),("movie","film"),
                          ("apple","appletv.fill"),("radio","radio.fill"),("listen","headphones"),
                          ("sport","soccerball"),("blu-ray","opticaldisc")] {
        if name.lowercased().contains(key) { return symbol }
    }
    return "tv.fill"
}

func deviceIcon(_ name: String) -> String {
    let text = name.lowercased()
    if ["audio","receiver","sound","speaker"].contains(where: text.contains) { return "hifispeaker.2.fill" }
    if text.contains("apple") { return "appletv.fill" }
    if text.contains("tv") || text.contains("television") { return "tv.fill" }
    if text.contains("bluetooth") { return "dot.radiowaves.left.and.right" }
    return "cpu"
}

private struct LivingRoom: View {
    @Environment(Session.self) private var model
    @Environment(\.scenePhase) private var phase
    @State private var chosen: String?
    @State private var stopping: ActivityState?
    @State private var plugins = false

    private var device: Device? { model.devices.first { $0.id == chosen } }
    private func send(_ action: Session.Action) {
        let state = model.current
        Task { await model.perform(action, expected: state) }
    }

    var body: some View {
        HStack(alignment: .top, spacing: 64) {
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    Text("Activities").font(.headline)
                    ForEach(model.activities.filter { $0.id != "-1" }) { item in
                        let active = model.running?.id == item.id
                        Button {
                            chosen = nil
                            if !active { send(.start(item.id)) }
                        } label: {
                            HStack {
                                Label(item.name, systemImage: activityIcon(item.name))
                                Spacer()
                                if active { Image(systemName: "waveform").accessibilityLabel("Active") }
                            }.frame(width: 495)
                        }.disabled(!model.ready)
                    }
                    Text("Devices").font(.headline).padding(.top)
                    ForEach(model.devices.filter { !$0.settings.hiddenOnRemote }) { item in
                        Button { chosen = item.id } label: {
                            Label(item.name, systemImage: deviceIcon(item.type)).frame(width: 495, alignment: .leading)
                        }
                    }
                    if !model.pluginStatus.isEmpty {
                        Button("Plugin status") { plugins = true }
                    }
                }.padding(28)
            }.frame(width: 650).focusSection()
            VStack(spacing: 24) {
                Text(device?.name ?? model.running?.name ?? "Living Room").font(.title.bold())
                if model.disconnected {
                    Label("Hub unavailable · Reconnecting…", systemImage: "wifi.slash").foregroundStyle(.orange)
                } else if model.current == nil || model.current?.transitioning == true {
                    ProgressView("Updating activity…")
                } else if let device {
                    Button("Activity remote") { chosen = nil }
                    ScrollView {
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: 300))], spacing: 28) {
                            ForEach(Array(device.catalog.enumerated()), id: \.offset) { _, entry in
                                Button(entry.label ?? entry.name) { send(.direct(device.id, entry)) }
                                    .disabled(!model.ready)
                            }
                        }.padding(26)
                    }
                } else if model.running != nil {
                    HStack(spacing: 45) {
                        VStack(spacing: 18) {
                            key("VolumeUp","speaker.plus")
                            key("Mute","speaker.slash")
                            key("VolumeDown","speaker.minus")
                        }
                        VStack(spacing: 18) {
                            key("DirectionUp","chevron.up")
                            HStack(spacing: 18) {
                                key("DirectionLeft","chevron.left")
                                key("Select","circle.inset.filled")
                                key("DirectionRight","chevron.right")
                            }
                            key("DirectionDown","chevron.down")
                        }
                        VStack(spacing: 18) {
                            key("Home","house")
                            key("Menu","list.bullet")
                            key("Back","arrow.uturn.left")
                        }
                    }
                    HStack(spacing: 20) {
                        key("Rewind","backward.fill")
                        if model.route("PlayPause") != nil { key("PlayPause","playpause.fill") }
                        else { key("Play","play.fill"); key("Pause","pause.fill") }
                        key("Stop","stop.fill")
                        key("FastForward","forward.fill")
                    }
                } else { Text("Choose an activity or device").foregroundStyle(.secondary) }
                if model.current?.state == 2 {
                    Button("Power off", systemImage: "power") { stopping = model.current }
                        .disabled(!model.ready)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(LinearGradient(colors: [.cyan.opacity(0.15), .white.opacity(0.03)],
                startPoint: .topLeading, endPoint: .bottomTrailing), in: RoundedRectangle(cornerRadius: 48))
            .focusSection()
            .onPlayPauseCommand {
                if device == nil, model.route("PlayPause") != nil { send(.key("PlayPause")) }
            }
        }
        #if DEBUG && targetEnvironment(simulator)
        .onAppear {
            let args = ProcessInfo.processInfo.arguments
            if args.contains("-fixture"), args.contains("-direct") { chosen = model.devices.first?.id }
        }
        #endif
        .task(id: phase) { if phase == .active { await model.monitor() } else { model.resetControl() } }
        .onDisappear { model.resetControl() }
        .confirmationDialog("End this activity?", isPresented: Binding(
            get: { stopping != nil }, set: { if !$0 { stopping = nil } })) {
            if let expected = stopping {
                Button("Power off", role: .destructive) { Task { await model.perform(.stop, expected: expected) } }
            }
        }
        .sheet(isPresented: $plugins) {
            VStack { Text("Plugins").font(.title); List(model.pluginStatus, id: \.self) { Text($0) } }.padding(80)
        }
    }

    private func key(_ name: String, _ icon: String) -> some View {
        Button { send(.key(name)) } label: { Image(systemName: icon).frame(width: 70, height: 45) }
            .accessibilityLabel(name)
            .disabled(!model.ready || model.route(name) == nil)
    }
}
