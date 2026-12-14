import AppleHubKit
import SwiftUI

struct Editor: View {
  @Environment(Session.self) var s
  let draft: Draft
  @State var plan = ActivitySettings(order: 1)
  @State var equipment: DeviceSettings?
  @State var discard = false
  @State var tab = 0
  @State var timingError: String?
  var dirty: Bool {
    switch draft {
    case .activity(let a): return a?.settings != plan
    case .device(let d): return d.settings != equipment
    }
  }
  var valid: Bool {
    let name = equipment?.name ?? plan.name
    return !name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
      && (equipment != nil || !plan.deviceIDs.isEmpty)
  }
  var body: some View {
    VStack(alignment: .leading, spacing: 16) {
      Text(
        equipment != nil
          ? "Device settings" : draft.id == "a" ? "New activity" : "Activity settings"
      ).font(.title.bold())
      Text("Local draft • Editing steps won’t run them.").foregroundStyle(.secondary)
      if let d = Binding($equipment) {
        deviceForm(d)
      } else {
        Picker("Section", selection: $tab) {
          Text("Details").tag(0)
          Text("Start sequence (\(plan.start.count))").tag(1)
          Text("Stop sequence (\(plan.stop.count))").tag(2)
        }.pickerStyle(.segmented).labelsHidden()
        if tab == 0 {
          Form {
            Section {
              TextField("Activity name", text: $plan.name)
              Stepper("Display order   \(plan.order)", value: $plan.order, in: 1...99)
              Text("Lower numbers appear first.").font(.caption).foregroundStyle(.secondary)
            }
            Section("Included devices") {
              ForEach(s.devices) { d in
                let required = plan.deviceIDs.contains(d.id) && plan.requiresDevice(d.id)
                HStack {
                  Toggle(
                    d.name,
                    isOn: Binding(
                      get: { plan.deviceIDs.contains(d.id) },
                      set: { on in
                        if on {
                          plan.deviceIDs.append(d.id)
                        } else {
                          plan.deviceIDs.removeAll { $0 == d.id }
                        }
                      })
                  ).disabled(required)
                  if required {
                    Text("Used in sequence").font(.caption).foregroundStyle(.secondary)
                  }
                }
              }
            }
          }.formStyle(.grouped)
        } else {
          Steps(
            steps: tab == 1 ? $plan.start : $plan.stop, failure: $timingError,
            devices: s.devices.filter { plan.deviceIDs.contains($0.id) }
          ).id(tab).onDisappear { timingError = nil }
        }
      }
      Spacer(minLength: 0)
      if s.message != nil || !s.online { Banner() }
      HStack {
        Text(
          !valid ? "Enter a name and include a device." : dirty ? "Unsaved changes" : "No changes"
        ).foregroundStyle(.secondary)
        Spacer()
        Button(dirty ? "Discard" : "Cancel") { if dirty { discard = true } else { s.closeDraft() } }
          .keyboardShortcut(.cancelAction)
        Button("Save to Hub") { Task { await save() } }.buttonStyle(.borderedProminent)
          .keyboardShortcut("s").disabled(
            !dirty || !valid || !s.online || !s.admin || timingError != nil)
      }.disabled(s.busy)
    }.disabled(s.busy).padding(24).frame(width: 674, height: 570)
      .onAppear {
        s.message = nil
        switch draft {
        case .device(let d): equipment = d.settings
        case .activity(let a):
          plan = a?.settings ?? ActivitySettings(order: min(99, s.activities.count + 1))
        }
      }
      .alert("Discard unsaved changes?", isPresented: $discard) {
        Button("Keep Editing", role: .cancel) {}
        Button("Discard", role: .destructive) {
          s.closeDraft()
        }
      }
  }
  func save() async {
    switch draft {
    case .activity(let a):
      let snapshot = plan
      await s.save { try await $0.saveActivity(snapshot, original: a) }
    case .device(let d):
      if let equipment { await s.save { try await $0.saveDevice(equipment, original: d) } }
    }
  }
  func deviceForm(_ d: Binding<DeviceSettings>) -> some View {
    Form {
      Section {
        TextField("Device name", text: d.name)
        Toggle("Always powered on", isOn: d.alwaysOn)
        Toggle("Hide on remotes", isOn: d.hiddenOnRemote)
        Toggle("Hide in web Devices tab", isOn: d.hiddenOnWeb)
      }
      if d.wrappedValue.emitterMask != nil {
        Section("IR routing") {
          HStack {
            ForEach([1, 2, 4], id: \.self) { bit in
              let mask = d.wrappedValue.emitterMask ?? 0
              Toggle(
                bit == 1 ? "Front blaster" : "Jack \(bit/2)",
                isOn: Binding(
                  get: { mask & bit != 0 },
                  set: { on in d.wrappedValue.emitterMask = on ? mask | bit : mask & ~bit })
              ).toggleStyle(.checkbox).disabled(mask == bit)
            }
          }
        }
      }
      Section("Timing in milliseconds") {
        field("Power on", d.warmup)
        field("Between devices", d.betweenDevices)
        field("Between keys", d.betweenKeys)
        field("Repeated key", d.repeatDelay)
      }
    }.formStyle(.grouped)
  }
  func field(_ title: String, _ value: Binding<Int>) -> some View {
    TextField(title, value: value, format: .number.grouping(.never)).monospacedDigit()
  }
}

struct Steps: View {
  @Binding var steps: [SequenceStep]
  @Binding var failure: String?
  let devices: [Device]
  var body: some View {
    VStack(alignment: .leading) {
      HStack {
        Menu("Add command") {
          ForEach(devices) { d in
            Menu(d.name) {
              ForEach(Array(d.catalog.enumerated()), id: \.offset) { _, entry in
                Button([entry.name, entry.detail].filter { !$0.isEmpty }.joined(separator: " • ")) {
                  do { steps.append(try SequenceStep(deviceID: d.id, command: entry)) } catch {
                    failure = error.localizedDescription
                  }
                }
              }
            }
          }
        }.frame(width: 160).disabled(devices.isEmpty)
        Button("Add delay", systemImage: "timer") {
          do { steps.append(try SequenceStep(delay: 500)) } catch {
            failure = error.localizedDescription
          }
        }
        Spacer()
        Text("Timing in ms").foregroundStyle(.secondary)
      }
      if let failure { Text(failure).foregroundStyle(.orange) }
      if steps.isEmpty {
        ContentUnavailableView(
          "No steps", systemImage: "list.number",
          description: Text("Include devices in Details, then add a command or delay."))
      }
      ScrollView {
        ForEach(Array(steps.enumerated()), id: \.offset) { i, item in
          HStack(spacing: 10) {
            Text("\(i+1)").foregroundStyle(.secondary).frame(width: 20)
            VStack(alignment: .leading) {
              Text(item.title).fontWeight(.medium)
              Text(item.detail(devices)).font(.caption).foregroundStyle(.secondary)
            }
            Spacer()
            if item.type == "Delay" || item.type == "Command" || item.type == "BTCommand" {
              if item.canHold { timing(i, item, true) }
              timing(i, item, false)
            }
            Button("Move up", systemImage: "arrow.up") { steps.swapAt(i, i - 1) }.disabled(i == 0)
            Button("Move down", systemImage: "arrow.down") { steps.swapAt(i, i + 1) }.disabled(
              i == steps.count - 1)
            Button("Remove", systemImage: "minus.circle") {
              steps.remove(at: i)
              failure = nil
            }
          }.labelStyle(.iconOnly).padding(12).background(
            .background, in: RoundedRectangle(cornerRadius: 10))
        }
      }
    }
  }
  func timing(_ i: Int, _ item: SequenceStep, _ hold: Bool) -> some View {
    VStack(alignment: .leading) {
      Text(hold ? "Hold" : "Delay").font(.caption)
      TextField(
        "",
        value: Binding(
          get: { hold ? item.hold : item.delay ?? 0 },
          set: { v in
            guard steps.indices.contains(i) else { return }
            let old = steps[i]
            do {
              steps[i] = try old.timed(delay: hold ? old.delay ?? 0 : v, hold: hold ? v : old.hold)
              failure = nil
            } catch { failure = error.localizedDescription }
          }), format: .number.grouping(.never)
      ).textFieldStyle(.roundedBorder).frame(width: 70)
    }
  }
}
