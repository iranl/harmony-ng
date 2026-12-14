import SwiftUI
import AppleHubKit

struct Handsets: View {
    @Environment(Session.self) var model
    @State private var pairing = false
    @State private var note = ""
    var body: some View {
        if model.hub?.isAdmin == false { Text("Sign in as an administrator to manage remotes.") }
        else {
            HStack(spacing: 56) {
                Image("harmony-ultimate").resizable().scaledToFit().frame(height: 490)
                ScrollView {
                    VStack(alignment: .leading, spacing: 25) {
                        Text("Harmony remotes").font(.title2)
                        if model.bluetooth?.hasHandset == true {
                            Text(model.bluetooth?.handsetConnected == true ? "Bluetooth remote · Connected" : "Bluetooth remote · Paired")
                        }
                        if model.remotes.isEmpty { Text(model.rfError ?? "No paired RF remotes") }
                        ForEach(model.remotes) { remote in
                            VStack(alignment: .leading) {
                                Text(remote.name)
                                Text(remote.linkSummary).font(.caption)
                                Text(remote.battery.map { "Battery · \($0)%" } ?? "Slot \(remote.id)").foregroundStyle(sky)
                            }.focusable()
                        }
                        Button("Refresh") { Task { if let api = model.client { await model.loadRemotes(api) } } }
                    }.padding(25)
                }.frame(width: 570, height: 530)
                Divider().frame(height: 480)
                Image("ps3-bd").resizable().scaledToFit().frame(height: 490)
                VStack(alignment: .leading, spacing: 26) {
                    Text("PS3 Blu-ray remote").font(.title2)
                    if model.bluetooth?.paired == true {
                        Text(model.bluetooth?.mappingAdvice ?? "").font(.caption)
                        Text(model.bluetooth?.connected == true ? "Connected" : "Paired").foregroundStyle(sky)
                    } else if model.bluetooth?.enabled == false {
                        Text("Enable Bluetooth on the Hub first.")
                    } else {
                        Text("Hold START and ENTER until the light blinks. Select Pair and keep holding both buttons.")
                        Button(pairing ? "Searching…" : "Pair") { pairing = true }.disabled(pairing)
                        Text(note.isEmpty ? model.btError ?? "" : note).font(.callout).foregroundStyle(sky)
                    }
                }.frame(width: 560)
            }
            .task(id: pairing) {
                guard pairing, let api = model.client else { return }
                defer { pairing = false }
                note = ""
                do {
                    try await api.pairPS3()
                    for _ in 0..<16 {
                        try await Task.sleep(for: .seconds(1))
                        let state = try await api.bluetooth()
                        try Task.checkCancellation()
                        guard api === model.client else { return }
                        model.bluetooth = state
                        if state.paired { return }
                    }
                    note = "No remote found. Hold both buttons and try again."
                } catch HubError.unauthorized { model.handle(HubError.unauthorized, from: api) }
                catch HubError.http(404) { note = "This Hub needs firmware with PS3 remote support." }
                catch { note = HubError.message(for: error) }
            }
        }
    }
}
