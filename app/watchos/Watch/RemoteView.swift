import AppleHubKit
import SwiftUI
import WatchKit

struct RemoteView: View {
    let target: RemoteTarget
    @Environment(WatchSession.self) private var model
    @State private var page = 0
    @State private var crown = 0
    @State private var adjustment: String?
    @FocusState private var focused: Bool

    private var title: String {
        switch target {
        case .device: model.targets(target).first?.name ?? "Device"
        case .activity: model.running?.name ?? "Remote"
        }
    }

    private var hasPad: Bool {
        ["DirectionUp", "DirectionDown", "DirectionLeft", "DirectionRight", "Select", "Home",
         "Back", "Menu"].contains { available($0) }
    }

    private var crownEnabled: Bool {
        page != 2 && model.ready && (available("VolumeUp") || available("VolumeDown"))
    }

    var body: some View {
        Group {
            if model.offline {
                RetryConnection()
            } else if !model.ready && model.active {
                ActivityProgress()
            } else {
                let rows = Playback.rows(available: available)
                TabView(selection: $page) {
                    if hasPad { controls { pad }.tag(0) }
                    if !rows.isEmpty { controls { media(rows) }.tag(1) }
                    more.tag(2)
                }
                .tabViewStyle(.page(indexDisplayMode: .automatic))
                .focusable(crownEnabled)
                .focused($focused)
                .digitalCrownRotation(detent: $crown, from: -100_000, through: 100_000,
                                      by: 1, sensitivity: .low, isHapticFeedbackEnabled: true)
                .onChange(of: crown) { old, new in
                    let key = new > old ? "VolumeUp" : "VolumeDown"
                    guard focused, crownEnabled, old != new, available(key) else { return }
                    model.tap(key, on: target)
                    adjustment = key
                }
                .task(id: crown) {
                    guard adjustment != nil else { return }
                    try? await Task.sleep(for: .milliseconds(750))
                    if !Task.isCancelled { adjustment = nil }
                }
                .onAppear {
                    if page == 0 && !hasPad { page = rows.isEmpty ? 2 : 1 }
                    if page == 1 && rows.isEmpty { page = hasPad ? 0 : 2 }
                    focused = crownEnabled
                }
                .onChange(of: page) { _, _ in
                    adjustment = nil
                    focused = crownEnabled
                }
                .onChange(of: crownEnabled) { _, enabled in focused = enabled }
                .onDisappear { adjustment = nil }
            }
        }
        .watchTitle(title)
        .navigationBarTitleDisplayMode(.inline)
        .onDisappear { model.stopKeys() }
    }

    private func available(_ key: String) -> Bool { model.command(key, on: target) != nil }

    private func controls(@ViewBuilder content: () -> some View) -> some View {
        VStack(spacing: 4) {
            content()
            if crownEnabled {
                Group {
                    if let adjustment {
                        let up = adjustment == "VolumeUp"
                        Label(up ? "Volume up" : "Volume down",
                              systemImage: up ? "speaker.plus.fill" : "speaker.minus.fill")
                    } else {
                        Label {
                            Text("Crown volume")
                        } icon: {
                            Image(systemName: "speaker.wave.2.fill").foregroundStyle(Color.sky)
                        }
                    }
                }
                .font(.caption2.weight(.semibold))
                .foregroundStyle(adjustment == nil ? Color.white.opacity(0.78) : .sky)
                .lineLimit(1).minimumScaleFactor(0.75)
                .accessibilityHint("Turn the Digital Crown to change volume.")
                .accessibilityIdentifier("crown-volume")
            }
        }
        .padding(.horizontal, 2)
        // Use part of the page indicator inset to keep three rows tappable on 40 mm.
        .padding(.bottom, -12)
    }

    private var pad: some View {
        GeometryReader { proxy in
            let size = proxy.size
            let diameter = min(size.height, size.width * 0.64)
            let rowHeight = size.height / 3
            let inset = (size.height - diameter) / 4

            // Rows keep the hit areas disjoint, even where the ring curves
            // toward a corner shortcut. All nine keys remain real buttons.
            VStack(spacing: 0) {
                HStack(spacing: 0) {
                    key("Back", "arrow.uturn.backward", "Remote back", .shortcut)
                        .frame(width: rowHeight)
                    key("DirectionUp", "chevron.up", "Up", .direction, symbolOffset: inset)
                    key("Home", "house.fill", "Home", .shortcut)
                        .frame(width: rowHeight)
                }
                HStack(spacing: 0) {
                    key("DirectionLeft", "chevron.left", "Left", .direction)
                    key("Select", "", "OK", .select).frame(width: rowHeight)
                    key("DirectionRight", "chevron.right", "Right", .direction)
                }
                .frame(width: max(diameter, rowHeight + 64))
                HStack(spacing: 0) {
                    key("Menu", "line.3.horizontal", "Menu", .shortcut)
                        .frame(width: rowHeight)
                    key("DirectionDown", "chevron.down", "Down", .direction, symbolOffset: -inset)
                    key("VolumeMute", "speaker.slash.fill", "Mute", .shortcut)
                        .frame(width: rowHeight)
                }
            }
            .frame(width: size.width, height: size.height)
            .background {
                Color.clear
                    .frame(width: diameter, height: diameter)
                    .remoteSurface(Circle(), tint: .ocean.opacity(0.64))
            }
        }
    }

    private func media(_ rows: [[Playback]]) -> some View {
        ForEach(rows, id: \.self) { row in
            let volume = row.first?.isVolume == true
            HStack(spacing: volume ? 0 : 4) {
                ForEach(row, id: \.self) { item in
                    let style: KeyStyle.Kind = switch item {
                    case .playPause, .play: .primary
                    case .quieter, .mute, .louder: .volume
                    default: .normal
                    }
                    key(item.rawValue, item.symbol, item.label, style, showsLabel: row.count == 1)
                }
            }
            .frame(maxHeight: 58)
            .background {
                if volume {
                    Color.clear.remoteSurface(Capsule(), tint: .ocean.opacity(0.46))
                }
            }
        }
    }

    private var more: some View {
        VStack(spacing: 5) {
            option("All commands", "list.bullet", .sky, .commands(target))
            if case .activity(let id) = target {
                option("Sleep timer", "moon.fill", .indigo, .sleep(id))
                PowerOffButton()
            }
        }
        .buttonStyle(RemoteOptionStyle())
        .font(.footnote.weight(.semibold))
        .lineLimit(1).minimumScaleFactor(0.75)
        .padding(.bottom, -10)
    }

    private func option(_ label: String, _ symbol: String, _ color: Color, _ destination: Destination) -> some View {
        NavigationLink(value: destination) {
            HStack(spacing: 5) {
                Image(systemName: symbol).foregroundStyle(color).frame(width: 18)
                Text(label)
                Spacer(minLength: 0)
                Image(systemName: "chevron.right").font(.caption2.bold()).foregroundStyle(.secondary)
            }
            .padding(.horizontal, 10)
        }
        .accessibilityLabel(label)
    }

    private func key(_ key: String, _ symbol: String, _ label: String,
                     _ style: KeyStyle.Kind, showsLabel: Bool = false, symbolOffset: CGFloat = 0) -> some View {
        Button {
            model.tap(key, on: target)
            WKInterfaceDevice.current().play(.click)
        } label: {
            Group {
                if symbol.isEmpty { Text(label).font(.headline.bold()).lineLimit(1).minimumScaleFactor(0.7) }
                else if showsLabel { Label(label, systemImage: symbol).font(.footnote.weight(.semibold)) }
                else {
                    Image(systemName: symbol)
                        .font(.body.weight(style == .direction ? .bold : .semibold))
                        .imageScale(style == .primary ? .large : .medium)
                        .offset(y: symbolOffset)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(KeyStyle(kind: style))
        .accessibilityLabel(label)
        .accessibilityIdentifier("key-" + key)
        .disabled(!available(key) || !model.ready)
    }
}

// Compact the transport controls, but keep the bottom volume row in a predictable
// order. Only display keys resolved by the current activity or device mapping.
enum Playback: String, CaseIterable {
    case playPause = "PlayPause", play = "Play", pause = "Pause", stop = "Stop"
    case rewind = "Rewind", forward = "FastForward"
    case previousChannel = "ChannelDown", nextChannel = "ChannelUp"
    case quieter = "VolumeDown", mute = "VolumeMute", louder = "VolumeUp"

    static func rows(available: (String) -> Bool) -> [[Playback]] {
        let keys = Set(allCases.filter { available($0.rawValue) })
        let transport: [Playback] = keys.contains(.playPause)
            ? [.playPause, keys.contains(.stop) ? .stop : .pause]
            : [.play, .pause, .stop]
        let channel = keys.contains(.previousChannel) || keys.contains(.nextChannel)
        let rows: [[Playback]]
        if channel {
            rows = [[.rewind, transport[0], .forward],
                    [.previousChannel] + transport.dropFirst() + [.nextChannel]]
        } else if keys.contains(.rewind) && keys.contains(.forward) {
            rows = [[.rewind, transport[0], .forward], Array(transport.dropFirst())]
        } else {
            rows = [transport, [.rewind, .forward]]
        }
        return (rows + [[.quieter, .mute, .louder]]).map { $0.filter(keys.contains) }.filter { !$0.isEmpty }
    }

    var isVolume: Bool { self == .quieter || self == .mute || self == .louder }

    var symbol: String {
        switch self {
        case .playPause: "playpause.fill"
        case .play: "play.fill"
        case .pause: "pause.fill"
        case .stop: "stop.fill"
        case .rewind: "backward.fill"
        case .forward: "forward.fill"
        case .previousChannel: "chevron.down.2"
        case .nextChannel: "chevron.up.2"
        case .quieter: "minus"
        case .mute: "speaker.slash.fill"
        case .louder: "plus"
        }
    }

    var label: String {
        switch self {
        case .playPause: "Play or pause"
        case .forward: "Fast forward"
        case .previousChannel: "Channel down"
        case .nextChannel: "Channel up"
        case .quieter: "Volume down"
        case .mute: "Mute"
        case .louder: "Volume up"
        default: rawValue
        }
    }
}

private struct RemoteOptionStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        let destructive = configuration.role == .destructive
        configuration.label
            .foregroundStyle(destructive ? Color(red: 1, green: 0.54, blue: 0.52) : .white)
            .frame(maxWidth: .infinity, minHeight: 32, maxHeight: 48)
            .remoteSurface(Capsule(), tint: destructive ? .red.opacity(0.24) : nil)
            .brightness(configuration.isPressed ? 0.18 : 0)
            .contentShape(Capsule())
    }
}

private struct KeyStyle: ButtonStyle {
    enum Kind { case normal, direction, primary, shortcut, select, volume }
    let kind: Kind
    @Environment(\.isEnabled) private var enabled
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    func makeBody(configuration: Configuration) -> some View {
        let foreground: Color = switch kind {
        case .primary, .select: .black
        case .volume: .sky
        default: .white
        }
        configuration.label
            .foregroundStyle(foreground)
            .background {
                switch kind {
                case .shortcut: Color.clear.remoteSurface(Circle()).padding(2.5)
                case .normal: Color.clear.remoteSurface(Capsule())
                case .primary: Capsule().fill(Color.sky.gradient)
                case .select:
                    Circle().fill(Color.sky.gradient)
                        .overlay(Circle().stroke(.black.opacity(0.65), lineWidth: 2))
                case .direction, .volume:
                    if configuration.isPressed { Circle().fill(.white.opacity(0.20)) }
                }
            }
            .opacity(enabled ? 1 : 0.33)
            .brightness(configuration.isPressed ? 0.18 : 0)
            .scaleEffect(configuration.isPressed && !reduceMotion ? 0.93 : 1)
    }
}

private struct RemoteSurface<S: InsettableShape>: ViewModifier {
    let shape: S
    let tint: Color?
    @Environment(\.colorSchemeContrast) private var contrast

    func body(content: Content) -> some View {
        if #available(watchOS 26, *), contrast == .standard {
            content.glassEffect(.regular.tint(tint), in: shape)
        } else {
            content.background(tint ?? .white.opacity(0.15), in: shape)
                .overlay(shape.strokeBorder(.white.opacity(contrast == .increased ? 0.55 : 0.15)))
        }
    }
}

private extension View {
    func remoteSurface(_ shape: some InsettableShape, tint: Color? = nil) -> some View {
        modifier(RemoteSurface(shape: shape, tint: tint))
    }
}

struct CommandList: View {
    let target: RemoteTarget
    @Environment(WatchSession.self) private var model

    @State private var search = ""

    private func entries(for device: Device) -> [DeviceCommand] {
        device.catalog.filter {
            search.isEmpty || $0.name.localizedCaseInsensitiveContains(search)
        }
    }

    var body: some View {
        let devices = model.targets(target).filter { !entries(for: $0).isEmpty }
        List {
            if devices.isEmpty {
                Text(search.isEmpty ? "No commands available" : "No matching commands").foregroundStyle(.secondary)
            }
            ForEach(devices) { device in
                Section(device.name) {
                    ForEach(Array(entries(for: device).enumerated()), id: \.offset) { _, entry in
                        Button {
                            model.tap(entry, deviceID: device.id, on: target)
                            WKInterfaceDevice.current().play(.click)
                        } label: {
                            VStack(alignment: .leading) {
                                Text(entry.name)
                                if let route = entry.plugin ?? entry.transport {
                                    Text(route).font(.caption2).foregroundStyle(.secondary)
                                }
                            }
                        }.disabled(!model.ready)
                    }
                }
            }
        }
        .watchTitle("Commands")
        .searchable(text: $search, prompt: "Search")
        .onDisappear { model.stopKeys() }
    }
}
