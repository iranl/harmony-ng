#if os(watchOS) || os(tvOS)
  import SwiftUI

  /// A fresh, read-only sample on open or explicit refresh. No additional control-loop traffic.
  public struct PluginStatusView: View {
    let load: @MainActor () async throws -> PluginSnapshot
    @State private var sample: PluginSnapshot?
    @State private var problem: String?
    @State private var refresh = 0
    @Environment(\.dismiss) private var dismiss

    public init(load: @escaping @MainActor () async throws -> PluginSnapshot) {
      self.load = load
    }

    public var body: some View {
      VStack(alignment: .leading) {
        #if os(tvOS)
          HStack {
            Label("Plugin status", systemImage: "puzzlepiece.extension").font(.title)
            Spacer()
            Button("Done") { dismiss() }
          }
          HStack(alignment: .top, spacing: 60) {
            VStack(alignment: .leading, spacing: 32) {
              Text("Hub capacity").font(.headline)
              if let sample {
                if sample.measures.isEmpty { Text("Usage unavailable").foregroundStyle(.secondary) }
                ForEach(sample.measures) { metric in
                  VStack(alignment: .leading, spacing: 8) {
                    Label(metric.title, systemImage: metric.symbol).font(.callout).foregroundStyle(
                      .secondary)
                    Text(metric.value).monospacedDigit().font(.title2.bold())
                  }
                }
              }
              Text(
                "Check what fits or manage plugins in the Plugin Library on iPhone, iPad or Mac."
              )
              .font(.caption).foregroundStyle(.secondary).fixedSize(
                horizontal: false, vertical: true)
              if sample != nil || problem != nil {
                Button("Refresh", systemImage: "arrow.clockwise") { reload() }
              }
            }.frame(width: 490, alignment: .leading).padding(44)
              .background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: 40))
              .focusSection()
            ScrollView {
              VStack(alignment: .leading, spacing: 28) { inventory }
                .frame(maxWidth: .infinity, alignment: .leading).padding(12)
            }.focusSection()
          }.padding(.top, 30)
        #else
          List { inventory }
        #endif
      }
      #if os(watchOS)
        .navigationTitle("Plugins")
      #else
        .padding(84)
        .background(
          LinearGradient(
            colors: [Color(red: 0.04, green: 0.15, blue: 0.22), .black],
            startPoint: .topLeading, endPoint: .bottomTrailing
          ).ignoresSafeArea()
        )
        .onExitCommand { dismiss() }
      #endif
      .task(id: refresh) { await check() }
    }

    private func reload() {
      problem = nil
      sample = nil
      refresh += 1
    }

    @ViewBuilder private var inventory: some View {
      if let sample {
        #if os(watchOS)
          if !sample.measures.isEmpty {
            Section("Hub capacity") {
              ForEach(sample.measures) { metric in
                VStack(alignment: .leading, spacing: 2) {
                  Text(metric.title).font(.caption2).foregroundStyle(.secondary)
                  Text(metric.value).font(.headline)
                }
                .accessibilityElement(children: .ignore)
                .accessibilityLabel(metric.summary)
                .accessibilityIdentifier(metric.id)
              }
            }
          }
        #endif
        if sample.items.isEmpty {
          Text("No plugins installed")
        } else {
          rows(sample.items.filter { !$0.isInput }, title: "Device plugins")
          rows(sample.items.filter(\.isInput), title: "Remote inputs")
        }
      } else if let problem {
        Label(problem, systemImage: "exclamationmark.circle").foregroundStyle(.orange)
      } else {
        ProgressView("Checking plugins…")
      }
      #if os(watchOS)
        if sample != nil || problem != nil {
          Button("Refresh", systemImage: "arrow.clockwise") { reload() }
          Text("Manage plugins on iPhone, iPad or Mac.").font(.footnote).foregroundStyle(.secondary)
        }
      #endif
    }

    @MainActor private func check() async {
      do {
        let fresh = try await load()
        try Task.checkCancellation()
        sample = fresh
      } catch is CancellationError {
        return
      } catch {
        guard !Task.isCancelled else { return }
        switch error {
        case HubError.http(404), HubError.http(501):
          problem = "This Hub doesn’t report plugin status."
        case HubError.http(403): problem = "Administrator required"
        default: problem = HubError.message(for: error)
        }
      }
    }

    @ViewBuilder private func rows(_ items: [PluginSnapshot.Item], title: String) -> some View {
      if !items.isEmpty {
        #if os(tvOS)
          Text(title).font(.headline).foregroundStyle(.white)
          ForEach(items) { item in
            HStack(spacing: 24) {
              Image(systemName: item.isInput ? "av.remote" : "puzzlepiece.extension.fill")
                .font(.title2).foregroundStyle(.cyan).frame(width: 82, height: 82)
                .background(.cyan.opacity(0.12), in: RoundedRectangle(cornerRadius: 22))
                .accessibilityHidden(true)
              VStack(alignment: .leading, spacing: 8) {
                Text(item.name).font(.headline)
                if !item.usage.isEmpty {
                  Text(item.usage).font(.caption).foregroundStyle(.secondary)
                }
                if item.pending { Text("Update pending").font(.caption).foregroundStyle(.orange) }
              }
              Spacer()
              Label(
                item.state.rawValue,
                systemImage: item.state == .running ? "checkmark.circle.fill" : "minus.circle"
              )
              .font(.callout).foregroundStyle(item.state == .running ? Color.mint : Color.secondary)
            }.padding(30).background(.white.opacity(0.08), in: RoundedRectangle(cornerRadius: 32))
              .accessibilityElement(children: .combine)
              .accessibilityIdentifier("plugin-" + item.id)
              .focusable()
          }
        #else
          Section(title) {
            ForEach(items) { item in
              VStack(alignment: .leading, spacing: 5) {
                Text(item.name).font(.headline)
                Label(
                  item.state.rawValue,
                  systemImage: item.state == .running ? "checkmark.circle.fill" : "minus.circle"
                )
                .font(.callout).foregroundStyle(
                  item.state == .running ? Color.mint : Color.secondary)
                if item.pending { Text("Update pending").font(.caption).foregroundStyle(.orange) }
                if let ram = item.ramBytes {
                  Text(PluginSnapshot.size(ram) + " RAM").font(.caption2).foregroundStyle(
                    .secondary)
                }
                if let disk = item.storageBytes {
                  Text(PluginSnapshot.size(disk) + " stored").font(.caption2).foregroundStyle(
                    .secondary)
                }
              }
              .accessibilityElement(children: .combine)
              .accessibilityIdentifier("plugin-" + item.id)
            }
          }
        #endif
      }
    }
  }
#endif
