#if HNG_INPUT
  import SwiftUI
  import AppleHubKit
  import DeviceLibrary

  enum Shelf: String, Identifiable {
    case devices = "Device plugins"
    case inputs = "Input plugins"
    var id: String { rawValue }
  }

  private struct PluginRow: Decodable, Identifiable, Equatable {
    struct Plan: Codable, Equatable {
      let title, route, body: String
    }
    let id, name, detail, state, source: String
    let input, installed: Bool
    let fit, usage: String?
    let blocked, setupReady: Bool?

    // Resource snapshots fluctuate. Only compare the actionable plugin identity.
    static func == (lhs: Self, rhs: Self) -> Bool {
      lhs.id == rhs.id && lhs.name == rhs.name && lhs.detail == rhs.detail &&
        lhs.state == rhs.state && lhs.source == rhs.source && lhs.input == rhs.input &&
        lhs.installed == rhs.installed && lhs.setupReady == rhs.setupReady && lhs.actions == rhs.actions
    }
    let actions: [Plan]
  }

  struct PluginShelf: View {
    @Environment(Session.self) private var session
    @Environment(\.dismiss) private var dismiss
    let api: HubClient
    let shelf: Shelf
    private struct Catalog: Decodable {
      let rows: [PluginRow]
      let bridge: PluginRow?
      let storage, memory: String
    }
    private struct Confirm: Identifiable {
      let row: PluginRow
      let plan: PluginRow.Plan
      var id: String { row.id }
    }
    @State private var hubName = "Harmony Hub"
    @State private var expanded: String?
    @State private var showUsage = false
    @State private var pairingHome = false
    @State private var pairingTV = false
    @State private var catalog: Catalog?
    // Keep the original inventory in this sheet only, never in preferences or diagnostics.
    @State private var inventorySnapshot: Data?
    @State private var rows: [PluginRow] = []
    @State private var pending: Confirm?
    @State private var busy = false
    @State private var message: String?
    @State private var hubID: String?
    @State private var offline = false
    @MainActor private func fetch(_ planned: Confirm? = nil, receipt: Data? = nil) async throws -> [PluginRow] {
      guard api === session.api, session.admin else { throw HubError.unauthorized }
      let status =
        try JSONSerialization.jsonObject(with: await api.equipmentPlugins("status"))
        as? [String: Any]
      guard let id = status?["hub_id"] as? String, !id.isEmpty, id.lowercased() != "unknown",
        hubID == nil || hubID == id, status?["role"] as? String == "admin",
        status?["auth_enabled"] as? Bool == true
      else {
        throw HubError.rejected("Check the Hub and sign in as administrator to manage plugins.")
      }
      hubID = id
      let hub = try await api.equipmentPlugins("plugins")
      let market: Data
      do {
        market = try await api.equipmentPlugins("plugins/marketplace")
        offline = false
      } catch HubError.unauthorized { throw HubError.unauthorized } catch {
        market = Data("{}".utf8)
        offline = true
      }
      let inventory = try JSONSerialization.jsonObject(with: hub) as? [String:Any] ?? [:]
      var system = [String:Any]()
      if inventory["mem_available_kb"] == nil || inventory["mem_total_kb"] == nil {
        do {
          let info = try JSONSerialization.jsonObject(with: await api.equipmentPlugins("system-info")) as? [String:Any]
          if info?["hub_id"] == nil || info?["hub_id"] as? String == id {
            for key in ["mem_total_kb", "mem_available_kb"] { system[key] = info?[key] }
          }
        } catch HubError.unauthorized { throw HubError.unauthorized }
        catch { /* Optional diagnostics. */ }
      }
      guard session.api === api else { throw CancellationError() }
      var request: [String: Any] = [
        "hub": inventory, "system": system,
        "market": try JSONSerialization.jsonObject(with: market)
      ]
      let baseline = try JSONSerialization.data(withJSONObject: request)
      if let planned {
        guard let inventorySnapshot else { throw HubError.invalidResponse }
        var check: [String: Any] = [
          "id": planned.row.id, "phase": receipt == nil ? "preflight" : "readback",
          "before": try JSONSerialization.jsonObject(with: inventorySnapshot),
          "plan": try JSONSerialization.jsonObject(with: JSONEncoder().encode(planned.plan))
        ]
        if let receipt { check["receipt"] = try JSONSerialization.jsonObject(with: receipt) }
        request["check"] = check
      }
      let input = try JSONSerialization.data(withJSONObject: ["catalog": request])
      let snapshot = try JSONDecoder().decode(Catalog.self, from: renderInput(input))
      hubName = status?["hub_name"] as? String ?? "Harmony Hub"
      inventorySnapshot = baseline
      catalog = snapshot
      return snapshot.rows.filter { $0.input == (shelf == .inputs) }
    }
    @MainActor private func refresh(_ confirmed: Confirm? = nil) async {
      guard !busy else { return }
      busy = true
      message = nil
      defer { busy = false }
      var sent = false
      do {
        rows = try await fetch(confirmed)
        guard let confirmed else { return }
        let bridgeSelected = shelf == .devices && catalog?.bridge == confirmed.row
        guard session.api === api, session.admin, let hubID,
          (rows.contains(confirmed.row) || bridgeSelected),
          confirmed.row.actions.contains(confirmed.plan)
        else {
          throw HubError.rejected("The plugin changed. Review the refreshed list.")
        }
        try Task.checkCancellation()
        sent = true
        let receipt = try await api.writeEquipmentPlugin(
          confirmed.plan.route, unit: hubID, payload: Data(confirmed.plan.body.utf8))
        rows = try await fetch(confirmed, receipt: receipt)
        message = "Verified the change to \(confirmed.row.name) on \(hubName)."
      } catch {
        rows = []
        catalog = nil
        inventorySnapshot = nil
        message =
          sent
          ? "Plugin change unconfirmed. Refresh before trying again."
          : (confirmed != nil && error as? HubError == nil
            ? "Couldn’t verify the plugin. Refresh before trying again." : HubError.message(for: error))
        if session.api === api, error as? HubError == .unauthorized { session.failure(error) }
      }
    }
    private func item(_ row: PluginRow) -> some View {
      let open = expanded == row.id
      let good = row.fit == "Likely to fit"
      let tint: Color = row.input ? .purple : .cyan
      let symbol = row.input ? "av.remote" : row.id == "apple-tv" ? "appletv"
        : row.id == "harmony-matter" ? "house.fill" : "hifispeaker.2"
      return VStack(alignment: .leading, spacing: 10) {
        HStack(spacing: 12) {
          Button {
            expanded = open ? nil : row.id
          } label: {
            HStack(spacing: 12) {
              Image(systemName: symbol).font(.title2).foregroundStyle(tint)
                .frame(width: 42, height: 42)
                .background(tint.opacity(0.13), in: RoundedRectangle(cornerRadius: 12))
              VStack(alignment: .leading, spacing: 4) {
                Text(row.name).font(.headline)
                if !row.state.isEmpty { Text(row.state).font(.callout).foregroundStyle(.secondary) }
                if let fit = row.fit, !fit.isEmpty {
                  Label(fit, systemImage: good ? "checkmark.circle" : row.blocked == true ? "exclamationmark.circle" : "info.circle")
                    .font(.callout.weight(.medium))
                    .foregroundStyle(good ? Color.green : row.blocked == true ? Color.orange : Color.secondary)
                }
              }
              Spacer()
              Image(systemName: open ? "chevron.up" : "chevron.down").foregroundStyle(.secondary)
            }.contentShape(Rectangle())
          }.buttonStyle(.plain).accessibilityHint("Show or hide plugin details")
          if row.id == "apple-tv" && row.setupReady == true && !row.input {
            Button("Set up") { pairingTV = true }
              .accessibilityLabel("Set up Apple TV")
          }
          if row.id == "harmony-matter" && row.setupReady == true && !row.input {
            Button("Pair a home") { pairingHome = true }
          }
          ForEach(row.actions.filter { $0.title != "Remove" }, id: \.title) { plan in
            Button(plan.title) { pending = Confirm(row: row, plan: plan) }
              .buttonStyle(.borderedProminent).buttonBorderShape(.capsule)
          }
        }
        if open && row.installed && row.setupReady != true && ["harmony-matter", "apple-tv"].contains(row.id) {
          Text("Check the plugin version, source and status in Hub setup before pairing.")
            .font(.callout).foregroundStyle(.secondary)
        }
        if open && !row.detail.isEmpty { Text(row.detail).fixedSize(horizontal: false, vertical: true) }
        if (showUsage || open), let usage = row.usage, !usage.isEmpty {
          Text(usage).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
        if open, let plan = row.actions.first(where: { $0.title == "Remove" }) {
          Button("Remove plugin", role: .destructive) { pending = Confirm(row: row, plan: plan) }
        }
      }.padding(14)
    }

    @ViewBuilder private func group(_ installed: Bool) -> some View {
      let items = rows.filter { $0.installed == installed }
      if !items.isEmpty {
        Text(installed ? "Installed" : "Discover").font(.title3.bold()).padding(.top, 4)
        VStack(spacing: 0) {
          ForEach(items) { row in
            if row.id != items.first?.id { Divider().padding(.leading, 68) }
            item(row)
          }
        }.background(.quaternary, in: RoundedRectangle(cornerRadius: 16))
      }
    }

    var body: some View {
      VStack(alignment: .leading, spacing: 14) {
        HStack {
          Text(shelf.rawValue).font(.title.bold())
          Spacer()
          if busy { ProgressView().controlSize(.small) }
          Button("Refresh") { Task { await refresh() } }
          Button("Done") { dismiss() }.keyboardShortcut(.cancelAction)
        }
        ScrollView {
          VStack(alignment: .leading, spacing: 12) {
            if let message { Text(message).foregroundStyle(.orange) }
            if offline { Text("Marketplace offline. Showing built-in and installed plugins.").font(.callout) }
            if let catalog {
              Button { showUsage.toggle() } label: {
                HStack {
                  VStack(alignment: .leading, spacing: 8) {
                    Text(hubName).font(.title2.bold())
                    Label(showUsage ? "Hide details" : "Hub details", systemImage: showUsage ? "chevron.up" : "chevron.down")
                      .foregroundStyle(Color.cyan)
                  }
                  Spacer()
                  product("harmony-hub").resizable().scaledToFit().frame(width: 88)
                    .shadow(color: .black.opacity(0.3), radius: 8, y: 5)
                }.padding(18).foregroundStyle(.white)
                  .background(LinearGradient(colors: [Color(red: 0.08, green: 0.13, blue: 0.21), Color(red: 0.08, green: 0.34, blue: 0.47)], startPoint: .leading, endPoint: .trailing), in: RoundedRectangle(cornerRadius: 18))
              }.buttonStyle(.plain)
              if showUsage {
                VStack(spacing: 8) {
                  LabeledContent("Storage", value: catalog.storage)
                  LabeledContent("Memory", value: catalog.memory)
                }.monospacedDigit().padding(14).background(.quaternary, in: RoundedRectangle(cornerRadius: 14))
              }
            }
            if shelf == .devices, let bridge = catalog?.bridge {
              Text("Smart home").font(.title3.bold()).padding(.top, 4)
              item(bridge).background(.quaternary, in: RoundedRectangle(cornerRadius: 16))
            }
            if rows.isEmpty && !busy && message == nil && (shelf == .inputs || catalog?.bridge == nil) {
              Text("No plugins available for this Hub.")
            }
            group(true)
            group(false)
            Text(shelf == .inputs ? "Open Handsets to pair and map your remote." : "Choose Set up on Apple TV to pair it or combine it with an infrared device.")
              .foregroundStyle(.secondary)
            if let url = URL(string: "/#/setup/plugins", relativeTo: api.origin) {
              Link("Configure in Hub setup ↗", destination: url.absoluteURL)
            }
          }.padding(.trailing, 6)
        }
      }.padding(24).frame(width: 560, height: 620).disabled(busy).interactiveDismissDisabled(busy)
        .task { await refresh() }
        .sheet(isPresented: $pairingTV, onDismiss: {
          Task { await refresh(); if session.api === api { await session.refresh() } }
        }) {
          AppleTVSetup(hubName: hubName) { operation, body in
            guard let hubID, session.api === api, session.admin else { throw CancellationError() }
            do {
              let result = try await api.appleTVEquipment(operation, unit: hubID, body: body)
              guard session.api === api, session.admin else { throw CancellationError() }
              return result
            } catch {
              if session.api === api, error as? HubError == .unauthorized { session.failure(error) }
              throw error
            }
          }
        }
        .sheet(isPresented: $pairingHome, onDismiss: { Task { await refresh() } }) {
          MatterGuide(request: { route, body in
            guard session.api === api, session.admin, let id = hubID else { throw CancellationError() }
            if let body {
              guard route == "plugins/action",
                try JSONSerialization.jsonObject(with: body) as? [String: String] ==
                  ["id": "harmony-matter", "action": "restart"] else { throw HubError.invalidAddress }
            } else if !["plugins", "status"].contains(route) { throw HubError.invalidAddress }
            let data: Data
            if let body {
              data = try await api.writeEquipmentPlugin(route, unit: id, payload: body)
            } else {
              data = try await api.equipmentPlugins(route)
            }
            guard session.api === api, session.admin else { throw CancellationError() }
            if route == "status" {
              guard (try JSONSerialization.jsonObject(with: data) as? [String: Any])?["hub_id"] as? String == id
                else { throw HubError.invalidResponse }
            }
            return data
          }, close: { pairingHome = false })
        }
        .alert(item: $pending) { item in
          let removing = item.plan.title == "Remove"
          let detail =
            removing
            ? "This may delete plugin data. Devices using it must be removed first."
            : (item.plan.body.contains("sha256")
              ? "Only install plugins you trust. Source\n" + item.row.source
              : "Use the bundled Hub plugin.")
          let run = {
            Task { await refresh(item) }
            return
          }
          return Alert(
            title: Text(item.plan.title + " · " + item.row.name + "?"), message: Text(detail),
            primaryButton: removing
              ? .destructive(Text("Remove"), action: run) : .default(Text("Continue"), action: run),
            secondaryButton: .cancel())
        }
    }
  }
#endif
