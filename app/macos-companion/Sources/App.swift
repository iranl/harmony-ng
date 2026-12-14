import AppleHubKit
import DeviceLibrary
import SwiftUI

@main struct Harmony: App {
  @State private var s = Session()
  @Environment(\.openWindow) var open
  var body: some Scene {
    Window("Harmony-NG Companion", id: "main") {
      Root().environment(s).frame(minWidth: 920, minHeight: 620)
        .onAppear {
          NSApp.setActivationPolicy(.regular)
          NSApp.activate(ignoringOtherApps: true)
        }
        .task { if s.ephemeral && s.hub == nil && !s.busy { await s.connect("127.0.0.1:18189") } }

    }.defaultSize(width: 1090, height: 730)
      .commands {
        CommandGroup(replacing: .newItem) {
          Button("New Activity…") {
            open(id: "main")
            s.draft = .activity(nil)
          }.keyboardShortcut("n").disabled(!s.admin || !s.online || s.busy || s.draft != nil)
        }
        CommandMenu("Activities") {
          ActivityMenu(session: s)
        }
        CommandMenu("Hub") {
          Button("Live Remote") {
            s.selection = .live
            open(id: "main")
          }.keyboardShortcut("1")
          Button("Compact Remote") { open(id: "mini") }.keyboardShortcut("2")
          Button("Handsets") {
            s.selection = .handsets
            open(id: "main")
          }.keyboardShortcut("3").disabled(!s.admin)
          Divider()
          Button("Refresh") { Task { await s.refresh() } }.keyboardShortcut("r").disabled(
            s.hub == nil || s.busy || s.draft != nil)
          Button("Switch Hub…") {
            s.leave()
            open(id: "main")
          }.keyboardShortcut("k").disabled(s.hub == nil || s.draft != nil || s.busy)
        }
      }
    MenuBarExtra("Harmony-NG", systemImage: "av.remote.fill") {
      ActivityMenu(session: s)
      Divider()
      Button("Open Harmony-NG", systemImage: "macwindow") {
        open(id: "main")
        NSApp.activate(ignoringOtherApps: true)
      }
      Button("Quit Harmony-NG") { NSApp.terminate(nil) }.disabled(s.draft != nil || s.busy)
    }.menuBarExtraStyle(.menu)

    Window("Compact Remote", id: "mini") {
      Mini().environment(s).fixedSize()
    }.windowResizability(.contentSize).windowStyle(.hiddenTitleBar)
  }
}
struct Mini: View {
  @Environment(Session.self) var s
  @Environment(\.openWindow) var open
  @State var pinned = true
  var body: some View {
    VStack(spacing: 12) {
      HStack {
        Spacer()
        Button {
          pinned.toggle()
        } label: {
          Image(systemName: pinned ? "pin.fill" : "pin")
        }.buttonStyle(.plain).help("Keep above other windows")
      }.padding(.trailing)
      if let a = s.active {
        HStack {
          Text(a.name).font(.title2.bold()).lineLimit(1)
          Spacer()
          Off()
        }.padding(.horizontal)
        Pad(activity: a, device: nil)
        Text(s.draft != nil ? "Editing • controls paused" : !s.online ? "Offline" : s.feedback)
          .foregroundStyle(.secondary).frame(height: 18)
      } else {
        Text("Nothing playing").font(.title2)
        Button("Open Harmony-NG") { open(id: "main") }
      }
    }.padding(12).frame(width: 336).background(ink).environment(\.colorScheme, .dark)
      .background(WindowLevel(pinned: pinned))
  }
}
struct WindowLevel: NSViewRepresentable {
  let pinned: Bool
  func makeNSView(context: Context) -> NSView { NSView() }
  func updateNSView(_ view: NSView, context: Context) {
    DispatchQueue.main.async { view.window?.level = pinned ? .floating : .normal }
  }
}
let ink = Color(red: 0.067, green: 0.099, blue: 0.16)
let ice = Color(red: 0.36, green: 0.82, blue: 1)
struct Root: View {
  #if HNG_INPUT
  @State private var shelf: Shelf?
  #endif
  @State private var library = false
  @Environment(Session.self) var s
  @Environment(\.openWindow) var open
  var body: some View {
    @Bindable var s = s
    Group {
      if let hub = s.hub {
        NavigationSplitView {
          List(selection: $s.selection) {
            Label("Live Remote", systemImage: "dot.radiowaves.left.and.right").tag(Page.live)
            if s.admin { Label("Handsets", systemImage: "av.remote").tag(Page.handsets) }
            #if HNG_INPUT
            if s.admin {
              Button("Input plugins", systemImage:"av.remote.fill") { shelf = .inputs }.disabled(!s.canControl)
            }
            #endif
            Section("Activities") {
              ForEach(s.activities.filter { matches($0.name) }) { a in
                HStack {
                  Label(a.name, systemImage: activityIcon(a.name))
                  Spacer()
                  if s.active?.id == a.id { Circle().fill(.green).frame(width: 8) }
                }.tag(Page.activity(a.id))
              }
            }
            Section("Devices") {
              if s.admin {
                #if HNG_INPUT
                Button("Device plugins",systemImage:"puzzlepiece.extension") { shelf = .devices }.disabled(!s.canControl)
                #endif
                Button("Add or manage devices", systemImage: "plus.circle") {
                  s.busy = true
                  library = true
                }.disabled(!s.online || s.busy || s.api == nil)
              }
              ForEach(
                s.devices.filter { matches($0.name + " " + $0.model + " " + $0.manufacturer) }
              ) { d in
                Label(d.name, systemImage: deviceIcon(d.name + d.type)).tag(Page.device(d.id))
              }
            }
          }.listStyle(.sidebar).searchable(
            text: $s.search, placement: .sidebar, prompt: "Activities and devices"
          )
          .safeAreaInset(edge: .bottom) {
            VStack(alignment: .leading, spacing: 4) {
              Label(
                s.admin ? "Administrator" : "Operator",
                systemImage: s.online ? "checkmark.circle" : "wifi.slash"
              ).font(.caption).foregroundStyle(.secondary)
              Label(hub.ramLabel, systemImage: "memorychip")
                .font(.caption).foregroundStyle(.secondary)
                .help("Estimated from total usable memory reported by this Hub.")
              Menu {
                if let policy = hub.policy { Text(policy.detail) }
                Button("Switch Hub…") { s.leave() }
                Button("Sign Out and Forget") { s.leave(signOut: true) }
              } label: {
                Text(hub.name)
              }.menuStyle(.borderlessButton).disabled(s.busy)
            }.padding()
          }
          .navigationSplitViewColumnWidth(min: 195, ideal: 224, max: 300)
        } detail: {
          VStack(spacing: 0) {
            if !s.online || s.message != nil { Banner() }
            Group {
              switch s.selection {
              case .handsets: Handsets()
              case .device(let id):
                if let d = s.devices.first(where: { $0.id == id }) {
                  Console(activity: nil, device: d).id(id)
                }
              case .activity(let id):
                if let a = s.activities.first(where: { $0.id == id }) {
                  Console(activity: a, device: nil).id(id)
                }
              default:
                if let a = s.active { Console(activity: a, device: nil).id(a.id) } else { Idle() }
              }
            }.frame(maxWidth: .infinity, maxHeight: .infinity)
          }.navigationTitle(hub.name).navigationSubtitle(
            !s.online
              ? "Offline"
              : s.current?.transitioning == true
                ? "Switching activities…"
                : s.active.map { "Playing • " + $0.name + s.sleepSummary } ?? "Everything’s off"
          )
          .toolbar {
            Button("Refresh", systemImage: "arrow.clockwise") { Task { await s.refresh() } }
              .disabled(s.busy)
            if s.admin {
              Button("New Activity", systemImage: "plus") { s.draft = .activity(nil) }.disabled(
                !s.online || s.busy)
            }
            Button("Compact Remote", systemImage: "pip.enter") { open(id: "mini") }
          }
        }
      } else {
        Connect()
      }
    }
    #if HNG_INPUT
    .sheet(item:$shelf,onDismiss:{Task{await s.refresh()}}) { which in
      if let api=s.api {PluginShelf(api:api,shelf:which).environment(s)}
    }
    #endif
    .sheet(
      isPresented: $library,
      onDismiss: {
        s.busy = false
        Task { await s.refresh() }
      }
    ) {
      if let client = s.api {
        DeviceLibraryView(
          request: { route, body in
            guard s.api === client else { throw CancellationError() }
            guard s.admin else { throw HubError.http(403) }
            guard s.online else { throw URLError(.notConnectedToInternet) }
            do { return try await client.libraryRequest(route, payload: body) }
            catch HubError.unauthorized {
              if s.api === client {
                library = false
                s.failure(HubError.unauthorized)
              }
              throw HubError.unauthorized
            }
          }, readyWare: catalog, close: { library = false }
        )
        .frame(width: 560, height: 590)
      }
    }.sheet(item: $s.draft) { draft in Editor(draft: draft).interactiveDismissDisabled() }
  }
  private var catalog: (any ReadyWareCatalog)? {
    #if DEBUG
      if s.ephemeral && ProcessInfo.processInfo.environment["HNG_LIBRARY_PREVIEW"] == "readyware" {
        return DeviceLibraryView.sampleCatalog
      }
    #endif
    return nil
  }

  func matches(_ name: String) -> Bool {
    s.search.isEmpty || name.localizedCaseInsensitiveContains(s.search)
  }
}
private struct HubNotice: ViewModifier {
  @Environment(Session.self) var s
  func body(content: Content) -> some View {
    content.onChange(of: s.message, initial: true) { _, message in
      if let message { AccessibilityNotification.Announcement(message).post() }
    }
  }
}
struct Banner: View {
  @Environment(Session.self) var s
  var body: some View {
    HStack {
      Image(systemName: s.login ? "key" : s.online ? "info.circle" : "wifi.slash")
        .accessibilityHidden(true)
      Text((s.message ?? HubError.unavailable) + (s.online || s.login ? "" : " Retrying…"))
        .modifier(HubNotice())
      Spacer()
      if !s.online && !s.login {
        Button("Reconnect") { Task { await s.refresh() } }.disabled(s.busy)
      } else if !s.login {
        Button("Dismiss", systemImage: "xmark") { s.message = nil }.labelStyle(.iconOnly)
          .buttonStyle(.plain)
      }
    }.padding(10).background(.orange.opacity(0.13))
  }
}
struct Connect: View {
  @Environment(Session.self) var s
  @StateObject var discovery = HubDiscovery()
  @State private var account = HubLogin()
  @FocusState private var passwordFocused: Bool
  @State var remember = true
  func connect(_ host: String) {
    guard !s.busy, !s.login || (account.isComplete && HubLogin.validUsername(account.username)) else { return }
    let submitted = account
    Task {
      await s.connect(host, user: submitted.username, password: submitted.password, remember: remember)
      if !s.login { account.password = "" }
    }
  }
  var body: some View {
    @Bindable var s = s
    HStack(spacing: 0) {
      VStack(spacing: 22) {
        product("harmony-hub").resizable().scaledToFit().frame(width: 252).shadow(
          color: .black.opacity(0.4), radius: 16, y: 12)
        Text("Harmony-NG").font(.system(size: 36, weight: .bold))
        Text("Companion for Mac").font(.title3).foregroundStyle(ice)
      }.frame(maxWidth: .infinity, maxHeight: .infinity).background(
        RadialGradient(
          colors: [Color(red: 0.12, green: 0.26, blue: 0.39), ink], center: .center, startRadius: 0,
          endRadius: 360)
      ).foregroundStyle(.white)
      VStack(alignment: .leading, spacing: 16) {
        Text(s.login ? "Sign in to your Hub" : "Connect to a Hub").font(.largeTitle.bold())
          .accessibilityAddTraits(.isHeader)
        if s.login {
          Text(s.address).textSelection(.enabled)
          HStack {
            Text("Use your local Hub account.").foregroundStyle(.secondary)
            Spacer()
            HubPasswordButton(origin: s.address, login: $account, onFailure: { s.message = $0 })
              .controlSize(.regular)
          }
          TextField("Username", text: $account.username)
            .textContentType(.username).autocorrectionDisabled()
            .onSubmit { passwordFocused = true }
          Text("Use admin or an email address. 1–63 letters, digits or _.@+-")
            .font(.caption).foregroundStyle(HubLogin.validUsername(account.username) ? Color.secondary : Color.orange)
          SecureField("Password", text: $account.password)
            .textContentType(.password).focused($passwordFocused)
            .onAppear { passwordFocused = true }
          Toggle("Remember this Mac", isOn: $remember)
          Text("Keychain saves a revocable Hub token. Your password stays in Apple Passwords.").font(.caption)
          HStack {
            Button("Back") {
              account = HubLogin()
              s.login = false
              s.message = nil
            }
            Spacer()
            Button("Sign In") { connect(s.address) }.keyboardShortcut(.defaultAction)
              .disabled(!account.isComplete || !HubLogin.validUsername(account.username))
          }
        } else {
          Text("Enter the address or choose a Hub on your network.").foregroundStyle(.secondary)
          HStack {
            TextField("hub.local or IP address", text: $s.address)
            Button("Connect") { connect(s.address) }.keyboardShortcut(.defaultAction).disabled(
              s.address.isEmpty)
          }
          Divider()
          Text("Nearby").font(.headline)
          if discovery.results.isEmpty { Text("Looking for Hubs…").foregroundStyle(.secondary) }
          ForEach(discovery.results.keys.sorted(), id: \.self) { key in
            if let host = discovery.results[key] {
              Button { s.address = host } label: {
                HStack {
                  VStack(alignment: .leading, spacing: 3) {
                    Text(key).fontWeight(.medium)
                    Text(host).lineLimit(1).truncationMode(.middle).font(.caption).foregroundStyle(.secondary)
                  }
                  Spacer()
                  Text(discovery.ramLabel(for: host)).font(.caption).foregroundStyle(.secondary)
                }.contentShape(Rectangle())
              }.buttonStyle(.plain)
            }
          }
          if !s.recent.isEmpty {
            Text("Recent").font(.headline)
            ScrollView {
              ForEach(s.recent, id: \.self) { host in
                HStack {
                  Button(host) { connect(host) }.buttonStyle(.link).lineLimit(1).truncationMode(.middle)
                  Text(discovery.ramLabel(for: host)).font(.caption).foregroundStyle(.secondary)
                  Spacer()
                  Button("Forget") { s.forget(host) }
                }
              }
            }.frame(maxHeight: 150)
          }
        }
        if !s.address.lowercased().hasPrefix("https://") {
          Label("HTTP is unencrypted. Use only on a trusted network.", systemImage: "lock.open")
            .font(.callout).foregroundStyle(.secondary)
        }
        if s.busy { ProgressView().controlSize(.small) }
        if let msg = s.message { Text(msg).modifier(HubNotice()) }
      }.frame(width: 386).padding(55).controlSize(.large).textFieldStyle(.roundedBorder).disabled(
        s.busy)
    }.ignoresSafeArea().onAppear { if !s.ephemeral { discovery.start() } }.onDisappear {
      discovery.stop()
    }
  }
}
