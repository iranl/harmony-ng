import SwiftUI
import AppleHubKit

@main
struct HarmonyWatch: App {
    var body: some Scene {
        WindowGroup { RootView() }
    }
}

extension Color {
    static let sky = Color(red: 0.28, green: 0.79, blue: 1)
    static let ocean = Color(red: 0.02, green: 0.32, blue: 0.53)
    static let connected = Color(red: 0.35, green: 0.95, blue: 0.69)
}

extension View {
    func watchTitle(_ title: String) -> some View {
        navigationTitle(title)
            .toolbarForegroundStyle(.white, for: .navigationBar)
            .containerBackground(for: .navigation) {
                LinearGradient(colors: [.ocean.opacity(0.32), .black, .black],
                               startPoint: .top, endPoint: .bottom)
            }
    }
}

private struct RootView: View {
    @Environment(\.scenePhase) private var scenePhase
    @State private var model = WatchSession.make()

    var body: some View {
        Group {
            if let hub = model.hub {
                ActivitiesView(name: hub.name)
            } else if model.needsLogin {
                NavigationStack { SignInView(origin: model.origin) }
                    .id(model.origin)
            } else {
                NavigationStack { HubPicker() }
            }
        }
        .disabled(model.hub == nil && model.busy)
        .overlay {
            if model.hub == nil && model.busy {
                ZStack {
                    Color.black.opacity(0.85).ignoresSafeArea()
                    ProgressView(model.needsLogin ? "Signing in…" : "Connecting…")
                }
            }
        }
        .environment(model)
        .tint(.sky)
        .onChange(of: scenePhase, initial: true) { _, phase in model.setActive(phase == .active) }
        .task { await model.resume() }
        .task(id: [model.hub != nil, model.active, model.current?.transitioning == true]) {
            if model.hub != nil && model.active { await model.monitor() }
        }
        .alert("Harmony-NG", isPresented: Binding(get: { model.message != nil }, set: {
            if !$0 { model.message = nil }
        })) {
            Button("OK") {}
        } message: { Text(model.message ?? "") }
    }
}

extension WatchSession {
    static func make() -> WatchSession {
        #if DEBUG && targetEnvironment(simulator)
        let args = ProcessInfo.processInfo.arguments
        if args.contains("-fixture") || args.contains("-loginFixture") {
            let login = args.contains("-loginFixture")
            let suite = "HarmonyWatch.fixture." + (login ? "login" : "open")
            let store = HubAccessStore(defaults: UserDefaults(suiteName: suite)!, service: suite)
            let address = login ? "http://127.0.0.1:18290" : "http://127.0.0.1:18289"
            if args.contains("-resetFixture") {
                store.defaults.removePersistentDomain(forName: suite)
                try? store.keychain.remove(address)
                if !args.contains("-emptyFixture") {
                    store.record(origin: address, name: "Living Room", reopen: !login)
                }
            }
            return WatchSession(access: store)
        }
        // Launching the unit test host must never reconnect a simulator's real Hub.
        if ProcessInfo.processInfo.environment["XCTestConfigurationFilePath"] != nil {
            let suite = "HarmonyWatch.tests.host"
            return WatchSession(access: HubAccessStore(defaults: UserDefaults(suiteName: suite)!, service: suite))
        }
        #endif
        return WatchSession()
    }
}
