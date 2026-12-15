import SwiftUI

public struct InputMapper: View {
  @StateObject private var session: InputSession
  @State private var category = 0
  @State private var review = false
  @State private var discard = false
  @State private var zoom = false
  @State private var device = ""
  private let close: () -> Void
  private let mint = Color(red: 0.32, green: 0.92, blue: 0.72)
  private let blue = Color(red: 0.35, green: 0.81, blue: 1)

  public init(slot: Int, request: @escaping LibraryRequest, close: @escaping () -> Void) {
    _session = StateObject(wrappedValue: InputSession(slot: slot, request: request))
    self.close = close
  }
  init(preview: InputSession) {
    _session = StateObject(wrappedValue: preview)
    _category = State(initialValue: 2)
    close = {}
  }
  private func exit() {
    if session.page?.dirty == true && !session.saved { discard = true } else { close() }
  }
  public var body: some View {
    VStack(spacing: 0) {
      HStack {
        Button(session.saved ? "Done" : "Close", action: exit).keyboardShortcut(.cancelAction)
        Spacer()
        Text("Map buttons").font(.headline)
        Spacer()
        Button(review ? "Edit" : "Review") { review.toggle() }
          .disabled(session.page?.dirty != true || session.saved || session.blocked)
      }.padding().disabled(session.busy)
      Divider()
      if let message = session.problem {
        Label(message, systemImage: "exclamationmark.triangle").foregroundColor(.orange)
          .padding().accessibilityAddTraits(.isStaticText)
      }
      if session.saved {
        Spacer()
        Image(systemName: "checkmark.circle.fill").font(.largeTitle).foregroundColor(mint)
        Text("Saved and verified").font(.title2.bold()).padding()
        if session.page?.screens.isEmpty == false {
          Text("Use Push settings on the Hub to sync this handset.")
        }
        Spacer()
      } else if let p = session.page {
        if review {
          ScrollView {
            VStack(alignment: .leading, spacing: 16) {
              Text("Review changes").font(.title.bold())
              Text(p.name).foregroundColor(blue)
              ForEach(p.changes.indices, id: \.self) { i in
                Text(p.changes[i]).padding().frame(maxWidth: .infinity, alignment: .leading)
                  .background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: 14))
              }
              Text("Only this button map will be saved. Editing never operates your equipment.")
                .foregroundColor(.secondary)
              Button("Save to Hub") { Task { await session.save() } }
                .buttonStyle(.borderedProminent).keyboardShortcut(.defaultAction)
                .disabled(session.blocked || session.busy)
            }.padding()
          }
        } else {
          GeometryReader { g in
            if g.size.width >= 680 {
              HStack(spacing: 0) {
                ScrollView { handset(p, height: max(635, g.size.height - 100)) }.frame(
                  width: g.size.width * 0.39)
                Divider()
                ScrollView { controls(p) }
              }
            } else {
              ScrollView {
                VStack(spacing: 0) {
                  handset(p, height: 550, compact: true)
                  controls(p)
                }
              }
            }
          }.disabled(session.busy || session.blocked)
        }
      } else {
        Spacer()
        if session.busy {
          ProgressView("Reading assignments…")
        } else {
          Button("Try again") { Task { await session.load() } }
        }
        Spacer()
      }
    }
    .overlay {
      if session.busy && session.page != nil {
        ProgressView().padding().background(.regularMaterial, in: Capsule())
      }
    }
    .background(
      LinearGradient(
        colors: [
          Color(red: 0.06, green: 0.15, blue: 0.23), Color(red: 0.035, green: 0.057, blue: 0.10),
        ], startPoint: .topLeading, endPoint: .bottomTrailing
      ).ignoresSafeArea()
    )
    .tint(blue).environment(\.colorScheme, .dark).interactiveDismissDisabled()
    .confirmationDialog(
      "Discard unsaved changes?", isPresented: $discard, titleVisibility: .visible
    ) {
      Button("Discard changes", role: .destructive, action: close)
      Button("Keep editing", role: .cancel) {}
    }.task { await session.load() }
  }

  private func select(_ key: String) {
    session.selected = key
    #if os(iOS)
      UISelectionFeedbackGenerator().selectionChanged()
    #endif
  }

  private func handset(_ p: InputPage, height: CGFloat, compact: Bool = false) -> some View {
    let scale = zoom ? max(2.15, height / p.height) : height / p.height
    let visibleHeight =
      compact
      ? min(p.height, (p.buttons.map(\.y).max() ?? p.height) + 32) * scale : p.height * scale
    return VStack(spacing: 10) {
      Text(p.name).font(.headline)
      HStack {
        Label("Assigned", systemImage: "circle.fill").foregroundColor(mint).font(.caption)
        Spacer()
        Button {
          zoom.toggle()
        } label: {
          Label(
            zoom ? "Fit" : "Zoom",
            systemImage: zoom ? "minus.magnifyingglass" : "plus.magnifyingglass")
        }
      }
      ScrollView(.horizontal, showsIndicators: false) {
        ZStack(alignment: .topLeading) {
          if let data = session.photo {
            #if os(macOS)
              if let img = NSImage(data: data) {
                Image(nsImage: img).resizable().accessibilityHidden(true)
              }
            #else
              if let img = UIImage(data: data) {
                Image(uiImage: img).resizable().accessibilityHidden(true)
              }
            #endif
          }
          ForEach(p.buttons) { k in
            let chosen = k.id == session.selected
            Button {
              select(k.id)
            } label: {
              Circle().fill(chosen ? blue.opacity(0.25) : Color.clear)
                .overlay(Circle().stroke(chosen ? blue : Color.clear, lineWidth: 2))
                .overlay(alignment: .topTrailing) {
                  if k.bound || k.summary.hasPrefix("Inherited") {
                    Circle().fill(k.bound ? mint : mint.opacity(0.6)).frame(width: 7, height: 7)
                      .shadow(radius: 2)
                  }
                }.contentShape(Rectangle())
            }.buttonStyle(.plain)
              .accessibilityLabel(Text(k.name)).accessibilityValue(Text(k.summary))
              .accessibilityAddTraits(chosen ? .isSelected : [])
              .frame(width: min(44, 22 * scale), height: min(44, 20 * scale))
              .position(x: k.x * scale, y: k.y * scale)
          }
        }.frame(width: p.width * scale, height: p.height * scale)
          .frame(height: visibleHeight, alignment: .top).clipped().frame(minWidth: 260)
      }.frame(maxWidth: max(260, p.width * scale))
    }.padding()
  }
  private func controls(_ p: InputPage) -> some View {
    let current = p.buttons.first { $0.id == session.selected }
    let browsing = session.scope.hasPrefix("d:")
    return VStack(alignment: .leading, spacing: 15) {
      Text("When this button works").font(.caption.weight(.semibold)).foregroundColor(.secondary)
      Picker(
        "Context",
        selection: Binding(
          get: { session.scope },
          set: { value in
            category = value.hasPrefix("d:") ? 1 : 0
            Task { await session.change(context: value) }
          })
      ) {
        Text("Default").tag("")
        ForEach(p.activities) { Text("During " + $0.name).tag("a:" + $0.id) }
        ForEach(p.screens) { Text("Browsing " + $0.name).tag("d:" + $0.id) }
      }.pickerStyle(.menu).labelsHidden().accessibilityLabel("Assignment context")
      VStack(alignment: .leading, spacing: 8) {
        HStack {
          Text(
            current.map { $0.name == $0.name.lowercased() ? $0.name.capitalized : $0.name }
              ?? "Select a button"
          ).font(.title2.bold())
          Spacer()
          Menu("All buttons") {
            ForEach(p.buttons) { k in
              Button(k.name.capitalized + (k.bound ? " ✓" : "")) { select(k.id) }
            }
          }
        }
        Text(current?.summary ?? "").foregroundColor(mint)
        HStack {
          Button("Reset button") { Task { await session.change("clear") } }.disabled(
            current?.bound != true)
          Spacer()
          Button("Undo") { Task { await session.change("undo") } }.disabled(p.changes.isEmpty)
        }.font(.callout)
      }.padding().background(blue.opacity(0.1), in: RoundedRectangle(cornerRadius: 16))
      if p.legacy {
        Label(
          "Legacy Bluetooth map. Another Bluetooth input would share these assignments.",
          systemImage: "exclamationmark.triangle"
        ).foregroundColor(.orange)
      }
      if !browsing {
        Picker("Assignment", selection: $category) {
          Text("Activities").tag(0)
          Text("Devices").tag(1)
          Text("Matter").tag(2)
        }.pickerStyle(.segmented)
      }
      if category == 0 && !browsing {
        ForEach(p.activities) { a in
          choice("Start " + a.name, "play.circle") {
            Task { await session.change("start", id: a.id) }
          }
        }
        choice("Stop current activity", "stop.circle") { Task { await session.change("stop") } }
      } else {
        commands(p, browsing: browsing)
      }
    }.padding(20)
  }
  private func choice(_ title: String, _ icon: String, run: @escaping () -> Void) -> some View {
    Button(action: run) {
      HStack(spacing: 12) {
        Image(systemName: icon).foregroundColor(blue)
        Text(title).multilineTextAlignment(.leading)
        Spacer()
        Image(systemName: "chevron.right").font(.caption).foregroundColor(.secondary)
      }.padding(.horizontal, 14).frame(minHeight: 46)
        .background(.white.opacity(0.065), in: RoundedRectangle(cornerRadius: 12))
    }.buttonStyle(.plain)
  }
  @ViewBuilder private func commands(_ p: InputPage, browsing: Bool) -> some View {
    let matter = !browsing && category == 2
    let available = p.commands.filter { $0.matter == matter }
    let names = available.reduce(into: [String: String]()) { $0[$1.id] = $1.device }
    let ids = names.keys.sorted()
    let chosen = ids.contains(device) ? device : ids.first ?? ""
    if matter {
      Text(
        available.isEmpty
          ? "No bridge buttons available. Open Matter in Setup, enable remote keys and check that the bridge is running. Older bridges may require a Harmony handset. Reopen the mapper afterwards."
          : "After saving, open Apple Home, find the bridge button and choose a scene or accessories for Single Press. Other remotes using that button share its automation."
      )
      .foregroundColor(.secondary)
    } else if !browsing && !ids.isEmpty {
      Picker("Device", selection: Binding(get: { chosen }, set: { device = $0 })) {
        ForEach(ids, id: \.self) { Text(names[$0] ?? "").tag($0) }
      }.pickerStyle(.menu)
    }
    if available.isEmpty && !matter { Text("No commands available for this device.") }
    if browsing {
      Text("Commands assigned to physical buttons stay off the touchscreen.").font(.callout)
    }
    LazyVStack(spacing: 10) {
      ForEach(available.indices, id: \.self) { i in
        let c = available[i]
        if matter || c.id == chosen {
          HStack {
            choice(c.name, matter ? "house" : "button.programmable") {
              Task { await session.change("bind", id: c.id, index: c.index) }
            }.disabled(!c.enabled)
            if browsing {
              if let key = c.hard {
                Text(key).font(.caption)
              } else {
                Button(c.visible ? "On screen" : "Hidden") {
                  Task { await session.change("toggle", id: c.id, index: c.index) }
                }
                .disabled(!c.enabled)
              }
            }
          }
        }
      }
    }
  }
}
