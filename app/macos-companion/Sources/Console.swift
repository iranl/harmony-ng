import AppleHubKit
import SwiftUI

struct Off: View {
  @Environment(Session.self) var s
  var body: some View {
    Button("All Off", systemImage: "power") { Task { await s.perform(.off) } }.tint(.red).disabled(
      !s.canControl || s.active == nil)
  }
}
struct Idle: View {
  @Environment(Session.self) var s
  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 20) {
        Text(s.current?.transitioning == true ? "Switching activities…" : "Everything’s off").font(
          .largeTitle.bold())
        Text(
          s.current?.transitioning == true
            ? s.progress : "Choose an activity to see its remote and setup."
        ).foregroundStyle(.secondary)
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 206), spacing: 16)], spacing: 16) {
          ForEach(s.activities) { a in
            Button {
              s.selection = .activity(a.id)
            } label: {
              VStack(alignment: .leading, spacing: 14) {
                Image(systemName: activityIcon(a.name)).font(.largeTitle).foregroundStyle(ice)
                HStack {
                  Text(a.name).font(.title3.bold())
                  Spacer()
                  Image(systemName: "chevron.right")
                }
              }.padding(22).foregroundStyle(.white).background(
                ink.gradient, in: RoundedRectangle(cornerRadius: 18))
            }.buttonStyle(.plain)
          }
        }
      }.padding(30)
    }
  }
}
struct Console: View {
  @Environment(Session.self) var s
  let activity: Activity?
  let device: Device?
  @State var filter = ""
  @State var showSteps = false
  var running: Bool { activity != nil && activity?.id == s.current?.id }
  var targets: [Device] {
    if let device { return [device] }
    return s.devices.filter { activity?.deviceIDs.contains($0.id) == true }
  }
  var body: some View {
    ScrollView {
      VStack(alignment: .leading, spacing: 24) {
        HStack(spacing: 12) {
          VStack(alignment: .leading, spacing: 6) {
            Text(device?.name ?? activity?.name ?? "").font(.largeTitle.bold())
            if let d = device {
              Text(
                [d.manufacturer, d.model, d.type, s.reported[d.id] ?? ""].filter { !$0.isEmpty }
                  .joined(separator: " • ")
              ).foregroundStyle(.secondary)
            } else {
              Label(running ? "Active now" : "Preview", systemImage: running ? "waveform" : "eye")
                .foregroundStyle(running ? Color.green : .secondary)
            }
          }
          Spacer()
          if s.admin {
            Button("Edit", systemImage: "slider.horizontal.3") {
              if let device { s.draft = .device(device) } else { s.draft = .activity(activity) }
            }.disabled(s.busy || !s.online || (device == nil && activity?.settings == nil))
          }
          if let activity, !running {
            Button("Start", systemImage: "play.fill") {
              Task { await s.perform(.start(activity.id)) }
            }.buttonStyle(.borderedProminent).disabled(!s.canControl)
          } else if running {
            Off()
          }
        }.controlSize(.large)
        if s.current?.transitioning == true {
          HStack {
            ProgressView().controlSize(.small)
            Text(s.progress)
          }
        }
        HStack(alignment: .top, spacing: 22) {
          VStack(spacing: 18) {
            HStack {
              Text("Remote").font(.title3.bold())
              Spacer()
              Text(
                device != nil ? "Direct" : s.mappedSlot.map { "Handset slot \($0)" } ?? "Automatic"
              )
              .foregroundStyle(ice)
            }
            Pad(activity: activity, device: device)
            Text(
              device == nil && !running
                ? "Start this activity to enable controls."
                : s.feedback.isEmpty ? "Click a key or focus the pad to use arrows." : s.feedback
            ).font(.callout).foregroundStyle(ice).lineLimit(1)
          }.padding(22).frame(width: 358).background(
            LinearGradient(
              colors: [Color(red: 0.12, green: 0.19, blue: 0.29), ink], startPoint: .topLeading,
              endPoint: .bottomTrailing), in: RoundedRectangle(cornerRadius: 24)
          ).environment(\.colorScheme, .dark)
          VStack(alignment: .leading, spacing: 16) {
            if let device {
              Text("Used in").font(.title3.bold())
              let uses = s.activities.filter {
                $0.deviceIDs.contains(device.id) || $0.settings?.requiresDevice(device.id) == true
              }
              if uses.isEmpty { Text("No activities").foregroundStyle(.secondary) }
              ForEach(uses) { a in link(a.name, activityIcon(a.name), "", .activity(a.id)) }
              Divider()
              Text("Send a command").font(.title3.bold())
              TextField("Find a command", text: $filter).textFieldStyle(.roundedBorder)
              LazyVStack(spacing: 6) {
                ForEach(Array(device.catalog.enumerated()), id: \.offset) { _, c in
                  if filter.isEmpty || c.name.localizedCaseInsensitiveContains(filter) {
                    Button {
                      Task { await s.perform(.direct(device.id, c)) }
                    } label: {
                      HStack {
                        VStack(alignment: .leading) {
                          Text(c.name)
                          if !c.detail.isEmpty {
                            Text(c.detail).font(.caption).foregroundStyle(.secondary)
                          }
                        }
                        Spacer()
                        Image(systemName: "paperplane")
                      }.frame(maxWidth: .infinity).padding(5)
                    }.disabled(!s.canControl)
                  }
                }
              }
            } else if let activity {
              Text("Devices").font(.title3.bold())
              ForEach(targets) { d in
                link(
                  d.name, deviceIcon(d.name + d.type),
                  [d.manufacturer, d.model, s.reported[d.id] ?? ""].filter { !$0.isEmpty }.joined(
                    separator: " "), .device(d.id))
              }
              Divider()
              if let settings = activity.settings {
                Text("Sequence preview").font(.title3.bold())
                Picker("Sequence", selection: $showSteps) {
                  Text("Start").tag(false)
                  Text("Stop").tag(true)
                }.labelsHidden().pickerStyle(.segmented)
                let steps = showSteps ? settings.stop : settings.start
                if steps.isEmpty { Text("No steps").foregroundStyle(.secondary) }
                ForEach(Array(steps.enumerated()), id: \.offset) { i, step in
                  HStack(spacing: 12) {
                    Text("\(i+1)").monospacedDigit().foregroundStyle(.secondary).frame(
                      width: 24, height: 24
                    ).background(.quaternary, in: Circle())
                    VStack(alignment: .leading, spacing: 3) {
                      Text(step.title).fontWeight(.medium)
                      if !step.detail(s.devices).isEmpty {
                        Text(step.detail(s.devices)).font(.callout).foregroundStyle(.secondary)
                      }
                    }
                  }
                }
              }
            }
          }.frame(maxWidth: .infinity, alignment: .leading)
        }
      }.padding(28).frame(maxWidth: 990)
    }.onAppear { s.feedback = "" }
  }
  func link(_ name: String, _ icon: String, _ sub: String, _ page: Page) -> some View {
    Button {
      s.selection = page
    } label: {
      HStack(spacing: 12) {
        Image(systemName: icon).foregroundStyle(Color.accentColor).font(.title2).frame(width: 28)
        VStack(alignment: .leading, spacing: 3) {
          Text(name).fontWeight(.medium)
          if !sub.isEmpty { Text(sub).font(.callout).foregroundStyle(.secondary) }
        }
        Spacer()
        Image(systemName: "chevron.right").foregroundStyle(.secondary)
      }.padding(12).background(.quaternary.opacity(0.55), in: RoundedRectangle(cornerRadius: 12))
    }.buttonStyle(.plain)
  }
}
extension DeviceCommand {
  var detail: String { [transport, plugin, id].compactMap { $0 }.joined(separator: " • ") }
}
extension SequenceStep {
  var title: String { type == "Delay" ? "Wait \(delay ?? 0) ms" : command.isEmpty ? type : command }
  func detail(_ devices: [Device]) -> String {
    [
      devices.first { $0.id == deviceID }?.name ?? deviceID, transport ?? "", plugin ?? "",
      hold > 0 ? "Hold \(hold) ms" : "",
      type != "Delay" && delay != nil ? "Delay \(delay!) ms" : "",
    ].filter { !$0.isEmpty }.joined(separator: " • ")
  }
}
struct Pad: View {
  @Environment(Session.self) var s
  let activity: Activity?
  let device: Device?
  @FocusState var focused: Bool
  var enabled: Bool { s.canControl && (device != nil || s.current?.id == activity?.id) }
  func binding(_ key: String) -> Command? {
    if let device { return s.map.deviceCommand(for: key, device: device) }
    let devices = s.devices.filter { activity?.deviceIDs.contains($0.id) == true }
    return s.map.command(for: key, activityID: activity?.id, devices: devices)
  }
  func press(_ key: String) {
    guard enabled, let c = binding(key) else { return }
    focused = true
    Task { await s.perform(.key(c)) }
  }
  func key(_ name: String, _ icon: String, _ size: CGFloat = 44) -> some View {
    let cmd = binding(name)
    let lit = s.pressed.values.contains { $0.lowercased() == name.lowercased() }
    return Button {
      press(name)
    } label: {
      Group {
        if icon == "OK" {
          Text("OK").fontWeight(.bold)
        } else {
          Image(systemName: icon).font(.system(size: 17, weight: .medium))
        }
      }
      .frame(width: size, height: size).foregroundStyle(icon == "OK" ? ink : Color.white)
      .background(icon == "OK" || lit ? ice : Color.white.opacity(0.07), in: Circle())
    }.buttonStyle(KeyStyle()).disabled(cmd == nil || !enabled).opacity(
      cmd == nil ? 0.26 : enabled ? 1 : 0.6
    ).accessibilityLabel(name)
      .help(
        cmd.map { c in
          (s.devices.first { $0.id == c.deviceID }?.name ?? c.deviceID) + " • " + c.name
        } ?? "Unassigned")
  }
  var body: some View {
    VStack(spacing: 22) {
      HStack(spacing: 18) {
        key("Back", "arrow.uturn.left")
        key("Home", "house")
        key("Menu", "line.3.horizontal")
        key("Guide", "list.bullet.rectangle")
        key("Info", "info")
      }
      HStack(spacing: 13) {
        rocker(true)
        ZStack {
          Circle().fill(.white.opacity(0.055)).overlay(Circle().stroke(.white.opacity(0.12)))
          VStack {
            key("DirectionUp", "chevron.up")
            Spacer()
            key("DirectionDown", "chevron.down")
          }
          HStack {
            key("DirectionLeft", "chevron.left")
            Spacer()
            key("DirectionRight", "chevron.right")
          }
          key("Select", "OK", 58)
        }.frame(width: 166, height: 166)
        rocker(false)
      }
      HStack(spacing: 10) {
        key("Rewind", "backward.fill")
        key("Pause", "pause.fill")
        key(binding("Play") == nil ? "PlayPause" : "Play", "play.fill", 54)
        key("Stop", "stop.fill")
        key("FastForward", "forward.fill")
      }.padding(7).background(.black.opacity(0.19), in: Capsule())
    }.focusable().focusEffectDisabled().focused($focused).overlay {
      RoundedRectangle(cornerRadius: 18).stroke(ice.opacity(focused ? 0.35 : 0), lineWidth: 1)
        .padding(-6).allowsHitTesting(false)
    }.onKeyPress { p in
      let keys: [KeyEquivalent: String] = [
        .upArrow: "DirectionUp", .downArrow: "DirectionDown", .leftArrow: "DirectionLeft",
        .rightArrow: "DirectionRight", .return: "Select",
        .space: binding("Play") == nil ? "PlayPause" : "Play", "=": "VolumeUp", "-": "VolumeDown",
        "m": "VolumeMute", "p": "Pause", "h": "Home", .delete: "Back",
      ]
      guard p.modifiers.intersection([.command, .control, .option]).isEmpty, let k = keys[p.key],
        enabled
      else { return .ignored }
      press(k)
      return .handled
    }
  }
  func rocker(_ vol: Bool) -> some View {
    VStack(spacing: 5) {
      key(vol ? "VolumeUp" : "ChannelUp", "plus")
      Text(vol ? "VOL" : "CH").font(.caption.bold()).foregroundStyle(ice)
      key(vol ? "VolumeMute" : "Exit", vol ? "speaker.slash" : "rectangle.portrait.and.arrow.right")
      key(vol ? "VolumeDown" : "ChannelDown", "minus")
    }.padding(5).background(.black.opacity(0.18), in: Capsule())
  }
}
struct KeyStyle: ButtonStyle {
  func makeBody(configuration: Configuration) -> some View {
    configuration.label.scaleEffect(configuration.isPressed ? 0.9 : 1).background(
      configuration.isPressed ? ice.opacity(0.6) : .clear, in: Circle())
  }
}
