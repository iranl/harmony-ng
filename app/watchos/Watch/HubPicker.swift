import AppleHubKit
import SwiftUI

struct HubPicker: View {
    @Environment(WatchSession.self) private var model
    @State private var removing: String?
    @State private var checks = [String:String]()
    @State private var checking = false

    var body: some View {
        Group {
            if model.recent.isEmpty {
                AddHub()
            } else {
                List {
                    ForEach(model.recent, id: \.self) { origin in
                        Button {
                            Task { await model.connect(origin) }
                        } label: {
                            VStack(alignment: .leading, spacing: 4) {
                                HStack {
                                    Text(model.access.name(for: origin) ?? "Harmony Hub").font(.headline)
                                    Spacer(minLength: 0)
                                    Image(systemName: "chevron.right").font(.caption.bold()).foregroundStyle(Color.sky)
                                }
                                Text(verbatim: origin).font(.caption2).foregroundStyle(.secondary)
                                    .fixedSize(horizontal: false, vertical: true)
                                if let check = checks[origin] {
                                    Text(check.replacingOccurrences(of: " · ", with: "\n"))
                                        .font(.caption).foregroundStyle(Color.sky)
                                }
                            }
                            .padding(.vertical, 3)
                        }
                        .accessibilityHint("Connect to this Hub")
                        .swipeActions {
                            Button("Forget", systemImage: "trash", role: .destructive) { removing = origin }
                        }
                    }
                    Button(checking ? "Checking…" : "Check saved Hubs", systemImage: "wifi") {
                        checking = true
                        checks = [:]
                    }
                    .font(.footnote.weight(.medium))
                    .disabled(checking)
                    .task(id: checking) {
                        guard checking else { return }
                        await withTaskGroup(of: (String, String).self) { group in
                            for origin in model.recent {
                                group.addTask { (origin, await HubLookup.check(origin)) }
                            }
                            for await (origin, result) in group where !Task.isCancelled {
                                checks[origin] = result
                            }
                        }
                        checking = false
                    }
                    NavigationLink { AddHub() } label: {
                        Label("Add Hub", systemImage: "plus")
                            .foregroundStyle(Color.sky)
                    }
                }
                .watchTitle("Hubs")
                .confirmationDialog("Forget this Hub?", isPresented: Binding(
                    get: { removing != nil }, set: { if !$0 { removing = nil } }
                ), presenting: removing) { address in
                    Button("Forget Hub", role: .destructive) {
                        Task { await model.remove(address, forget: true) }
                    }
                } message: { address in Text(address) }
            }
        }
    }
}

private extension View {
    // watchOS dims the system placeholder even when a foreground style is set.
    // Keep the native entry sheet and give the empty field a readable prompt.
    func fieldPrompt(_ prompt: String, whenEmpty empty: Bool) -> some View {
        accessibilityLabel(prompt)
            .overlay(alignment: .leading) {
                if empty {
                    Text(prompt)
                        .foregroundStyle(.white.opacity(0.75))
                        .lineLimit(1).minimumScaleFactor(0.8)
                        .padding(.horizontal, 10)
                        .allowsHitTesting(false)
                        .accessibilityHidden(true)
                }
            }
    }
}

private struct AddHub: View {
    @Environment(WatchSession.self) private var model
    @Environment(\.dynamicTypeSize) private var typeSize
    @State private var address = ""
    @State private var byID = false
    @State private var checking = false
    @State private var result: String?
    private var endpoint: String? {
        let trimmed = address.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        return byID ? HubLookup.host(trimmed) : trimmed
    }

    var body: some View {
        ScrollViewReader { proxy in
            addressForm
                .onChange(of: result) { _, reply in
                    if reply != nil { proxy.scrollTo("address-check", anchor: .bottom) }
                }
        }
        .watchTitle("Add Hub")
        .onChange(of: address) { _, _ in checking = false; result = nil }
        .onChange(of: byID) { _, _ in checking = false; result = nil }
    }

    private var addressForm: some View {
        ScrollView {
            VStack(spacing: 4) {
                Toggle("Use Hub ID", isOn: $byID)
                    .font(.footnote.weight(.medium))
                    .padding(.horizontal, 6)
                TextField("", text: $address)
                    .textContentType(.URL)
                    .autocorrectionDisabled()
                    .fieldPrompt(byID ? "Hub ID" : "Hub IP or name", whenEmpty: address.isEmpty)
                if byID, !address.isEmpty {
                    if let endpoint {
                        ViewThatFits(in: .horizontal) {
                            Text(verbatim: endpoint).fixedSize()
                            Text(verbatim: endpoint).fontWidth(.condensed)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                        .font(.caption2).foregroundStyle(Color.sky)
                        .multilineTextAlignment(.center)
                    } else {
                        Text("Check the Hub ID. Use letters, numbers and hyphens.")
                            .font(.caption2).foregroundStyle(.orange)
                    }
                }
                let actions = typeSize >= .xxLarge
                    ? AnyLayout(VStackLayout(spacing: 5))
                    : AnyLayout(HStackLayout(spacing: 5))
                actions {
                    Button {
                        result = nil
                        checking = true
                    } label: {
                        if checking { ProgressView().controlSize(.small) }
                        else { Text("Check") }
                    }
                    .accessibilityLabel(checking ? "Checking…" : "Check address")
                    .accessibilityHint("Check this Hub without signing in.")
                    Button("Connect") {
                        if let endpoint { Task { await model.connect(endpoint) } }
                    }
                    .buttonStyle(.borderedProminent)
                    .tint(Color.sky)
                    .foregroundStyle(.black)
                }
                .font(.footnote.weight(.semibold))
                .buttonBorderShape(.capsule)
                .disabled(checking || endpoint == nil)
                .task(id: checking) {
                    guard checking, let endpoint else { return }
                    let reply = await HubLookup.check(endpoint)
                    guard !Task.isCancelled, self.endpoint == endpoint else { return }
                    result = reply
                    checking = false
                }
                if let result {
                    Text(result.replacingOccurrences(of: " · ", with: "\n"))
                        .font(.footnote).foregroundStyle(Color.sky)
                        .multilineTextAlignment(.center)
                        .padding(.bottom, 8)
                        .id("address-check")
                }
                VStack(alignment: .leading, spacing: 4) {
                    Text("Use trusted Wi-Fi.")
                        .font(.footnote.weight(.medium))
                    Text("HTTP on port 8089 is unencrypted.")
                        .font(.caption2).foregroundStyle(.secondary)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.top, 4)
                .padding(.horizontal, 8)
            }
        }
    }
}

struct SignInView: View {
    let origin: String
    @Environment(WatchSession.self) private var model
    @State private var login = HubLogin()
    @State private var reveal = false
    @State private var help = false
    @Environment(\.scenePhase) private var scenePhase

    var body: some View {
        ScrollView {
            VStack(spacing: 6) {
                HubIdentity(name: model.access.name(for: origin) ?? "Harmony Hub", origin: origin)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 5)
                if URL(string: origin)?.scheme?.lowercased() == "http" {
                    HStack(alignment: .firstTextBaseline, spacing: 4) {
                        Image(systemName: "lock.open.fill").imageScale(.small).accessibilityHidden(true)
                        Text("Unencrypted HTTP.\nTrusted Wi‑Fi only.")
                    }
                    .font(.caption2.weight(.medium)).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 5)
                }
                HubPasswordButton(origin: origin, login: $login, onFill: { reveal = false }) { _ in
                    help = true
                }
                TextField("", text: $login.username)
                    .textContentType(.username)
                    .autocorrectionDisabled()
                    .fieldPrompt("Username", whenEmpty: login.username.isEmpty)
                if reveal {
                    TextField("", text: $login.password)
                        .textContentType(.password)
                        .autocorrectionDisabled()
                        .fieldPrompt("Password", whenEmpty: login.password.isEmpty)
                        .privacySensitive()
                } else {
                    SecureField("", text: $login.password)
                        .textContentType(.password)
                        .fieldPrompt("Password", whenEmpty: login.password.isEmpty)
                }
                Toggle("Show password", isOn: $reveal).font(.footnote).padding(.horizontal, 4)
                Button("Sign in & remember") { submit(remember: true) }
                    .font(.footnote.weight(.semibold))
                    .buttonStyle(.borderedProminent)
                    .tint(Color.sky)
                    .foregroundStyle(.black)
                    .disabled(!login.isComplete)
                Button("Sign in once") { submit(remember: false) }
                    .disabled(!login.isComplete)
                Text("Remember saves access on this watch for this Hub address.")
                    .font(.caption2).foregroundStyle(.secondary)
                    .padding(.horizontal, 5)
                Button("Password help") { help = true }
                Button("Change Hub") { model.leave() }
            }
        }
        .watchTitle("Sign in")
        .sheet(isPresented: $help) {
            ScrollView {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Password manager").font(.headline)
                    Text("Save a separate login for each Hub. Add this URL to each entry.")
                    Text(verbatim: hubPasswordSite).foregroundStyle(Color.sky)
                    Text("Check that the login matches this Hub before signing in. You can also type your password.")
                }.font(.footnote)
            }
        }
        .onChange(of: scenePhase) { _, phase in
            if phase != .active { reveal = false }
            if phase == .background { login.password = "" }
        }
        .onDisappear { login = HubLogin(); reveal = false }
    }

    private func submit(remember: Bool) {
        guard login.isComplete, model.needsLogin, model.origin == origin else { return }
        let submitted = login
        login.password = ""
        reveal = false
        Task { await model.connect(origin, login: submitted, remember: remember) }
    }
}

private struct HubIdentity: View {
    let name: String
    let origin: String

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 6) {
                Image(systemName: "dot.radiowaves.left.and.right")
                    .foregroundStyle(Color.sky).accessibilityHidden(true)
                Text(name).font(.headline)
            }
            Text(verbatim: origin).font(.caption2).foregroundStyle(.white.opacity(0.78))
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

extension WatchSession {
    var connectionText: String {
        if offline { return "Offline" }
        return checking ? "Checking…" : "Connected"
    }
}

struct ConnectionLabel: View {
    @Environment(WatchSession.self) private var model

    var body: some View {
        Label(model.connectionText, systemImage: model.offline ? "wifi.exclamationmark" :
                model.checking ? "arrow.clockwise" : "checkmark.circle.fill")
            .foregroundStyle(model.offline ? .orange : model.checking ? .sky : Color.connected)
            .font(.caption.weight(.semibold))
    }
}

struct HubSettings: View {
    @Environment(WatchSession.self) private var model
    @State private var confirm = false
    var body: some View {
        List {
            VStack(alignment: .leading, spacing: 4) {
                HubIdentity(name: model.hub?.name ?? "Hub", origin: model.origin)
                ConnectionLabel()
                Divider()
                let version = model.hub?.firmware ?? "Unknown"
                let ram = model.hub?.ramLabel ?? "RAM unknown"
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 5) {
                        Text((version.first?.isNumber == true ? "v" : "Firmware ") + version)
                            .accessibilityLabel("Firmware " + version)
                        Text("·").foregroundStyle(.secondary).accessibilityHidden(true)
                        Text(ram)
                    }.fixedSize()
                    VStack(alignment: .leading, spacing: 3) {
                        Text("Firmware " + version)
                        Text(ram)
                    }
                }
                .font(.footnote)
                if let policy = model.hub?.policy { Text(policy.detail).font(.footnote) }
                if model.signedIn {
                    Label(model.remembered ? "Remembered" : "Signed in once", systemImage: "key.fill")
                        .font(.caption2).foregroundStyle(Color.sky)
                }
            }
            .padding(.vertical, 3)
            Button(model.busy ? "Refreshing…" : "Refresh", systemImage: "arrow.clockwise") {
                Task { await model.refresh() }
            }
            if model.hub?.isAdmin == true {
                NavigationLink {
                    PluginStatusView { try await model.readPlugins() }.id(model.origin)
                } label: {
                    Label("Plugin status", systemImage: "puzzlepiece.extension")
                }
            }
            Button("Switch Hub", systemImage: "arrow.left.arrow.right") { model.leave() }
            if model.signedIn {
                Button("Sign out", systemImage: "rectangle.portrait.and.arrow.right", role: .destructive) {
                    confirm = true
                }
                .tint(.red)
            }
        }
        .disabled(model.busy)
        .watchTitle("Hub")
        .confirmationDialog("Sign out of this Hub?", isPresented: $confirm, titleVisibility: .visible) {
            Button("Sign out", role: .destructive) {
                Task { await model.remove(model.origin, forget: false) }
            }
        }
    }
}

// Standalone watchOS cannot browse Bonjour services. Resolve only a user-supplied
// Hub ID through the firmware's hostname convention, or check known origins.
enum HubLookup {
    static func host(_ raw: String) -> String? {
        let id = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard (1...52).contains(id.utf8.count), id != "unknown", !id.hasPrefix("-"), !id.hasSuffix("-"),
              id.allSatisfy({ $0.isASCII && ($0.isNumber || $0.isLetter || $0 == "-") }) else { return nil }
        return "harmony-ng-\(id).local"
    }

    static func check(_ address: String) async -> String {
        do {
            // No Keychain lookup, saved grant, automatic login or configuration write.
            let api = try HubClient(address: address)
            let info = try await api.status()
            return [info.name, info.ramLabel, info.firmware].joined(separator: " · ")
        } catch HubError.unauthorized { return "Reachable · Sign-in required" }
        catch HubError.http(403) { return "Reachable · Restricted" }
        catch { return HubError.message(for: error) }
    }
}
