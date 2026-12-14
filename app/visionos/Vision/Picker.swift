import SwiftUI
import AppleHubKit

struct HubPicker: View {
    @EnvironmentObject var hub: Session
    @StateObject private var discovery = HubDiscovery()
    @State private var address = ""
    @State private var remember = false
    @State private var removing: String?
    @State private var account = HubLogin()
    @FocusState private var focus: Field?
    enum Field { case address, username, password }

    var body: some View {
        HStack(spacing: 42) {
            VStack(spacing: 14) {
                Image("harmony-hub").resizable().scaledToFit().frame(width: 220)
                    .accessibilityHidden(true)
                Text("Harmony-NG").font(.largeTitle.bold())
                Text("By iranl and contributors").foregroundStyle(.secondary)
            }
            .frame(maxHeight: .infinity)
            .frame(width: 310)
            .background(.teal.opacity(0.12), in: .rect(cornerRadius: 36))
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    if hub.needsLogin {
                        Text("Sign in").font(.title)
                        Text(hub.origin).foregroundStyle(.secondary)
                        TextField("Username", text: $account.username)
                            .textContentType(.username).submitLabel(.next)
                            .focused($focus, equals: .username)
                            .onSubmit { focus = .password }
                        SecureField("Password", text: $account.password)
                            .textContentType(.password)
                            .focused($focus, equals: .password)
                            .onSubmit(login)
                        Toggle("Remember on this Vision Pro", isOn: $remember)
                        HStack {
                            Button("Back") { account = HubLogin(); hub.leave() }
                            HubPasswordButton(origin: hub.origin, login: $account, onFailure: { hub.problem = $0 })
                            Button("Sign in", action: login).buttonStyle(.borderedProminent)
                                .disabled(!account.isComplete)
                        }
                    } else {
                        Text("Choose a Hub").font(.title)
                        HStack {
                            TextField("Hub address or IP", text: $address)
                                .focused($focus, equals: .address)
                                .onSubmit { hub.connect(address) }
                            Button("Connect") { hub.connect(address) }
                                .buttonStyle(.borderedProminent).disabled(address.isEmpty)
                        }
                        Text("Use a trusted network. HTTP sends sign-in details in clear text.")
                            .font(.footnote).foregroundStyle(.secondary)
                        if !hub.recent.isEmpty {
                            Text("Recent").font(.headline)
                            ForEach(hub.recent, id: \.self) { origin in
                                HStack {
                                    choice(origin, origin)
                                    Button("Forget", systemImage: "xmark") { removing = origin }
                                        .labelStyle(.iconOnly)
                                }
                            }
                        }
                        Text("Nearby").font(.headline)
                        ForEach(discovery.results.keys.sorted(), id: \.self) { name in
                            if let host = discovery.results[name] { choice(name, host) }
                        }
                        if discovery.results.isEmpty {
                            Text(discovery.unavailable ? "Allow Local Network access in Settings or enter an address." : "Looking for Hubs on your network…")
                                .foregroundStyle(.secondary)
                        }
                    }
                    if hub.working { ProgressView() }
                }
                .textInputAutocapitalization(.never).autocorrectionDisabled()
                .disabled(hub.working).padding(12)
            }
            .onChange(of: hub.needsLogin) { _, login in focus = login ? .password : nil }
        }
        .confirmationDialog("Forget Hub and revoke saved access?", isPresented: Binding(
            get: { removing != nil }, set: { if !$0 { removing = nil } })) {
            if let address = removing {
                Button("Forget Hub", role: .destructive) { hub.forget(address) }
            }
        }
        .onChange(of: hub.origin) { _, _ in account = HubLogin(); remember = false }
        .padding(36)
        .onAppear { discovery.start() }
        .onDisappear { discovery.stop() }
    }

    private func login() {
        guard account.isComplete, !hub.working else { return }
        hub.login(account.username, account.password, remember: remember)
        remember = false
        account.password = ""
    }

    private func choice(_ name: String, _ host: String) -> some View {
        Button { hub.connect(host) } label: {
            HStack {
                Image(systemName: "network")
                VStack(alignment: .leading) {
                    Text(name)
                    Text(discovery.ramLabel(for: host)).font(.caption).foregroundStyle(.secondary)
                    if host != name { Text(host).font(.caption).foregroundStyle(.secondary) }
                }
                Spacer()
                Image(systemName: "chevron.right")
            }.frame(minHeight: 56)
        }
    }
}
