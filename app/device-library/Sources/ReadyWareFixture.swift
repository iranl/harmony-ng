import Foundation

#if (DEBUG && os(macOS)) || (LIBRARY_SIMULATOR && targetEnvironment(simulator))
  // Only for isolated debug sessions with a loopback Hub. All records are synthetic.
  extension DeviceLibraryView {
    public static var sampleCatalog: any ReadyWareCatalog { ReadyWareFixture() }
  }

  struct ReadyWareFixture: ReadyWareCatalog {
    let sampleHint: String? = "Sample catalog · Search Aurora, CD-20 or Television. No live lookup."
    private let records = [
      ReadyWareMatch(id: "deck-a", brand: "Aurora", model: "CD-20", category: "CD player"),
      ReadyWareMatch(id: "deck-b", brand: "Aurora", model: "CD-200", category: "CD player"),
      ReadyWareMatch(id: "screen", brand: "Aurora", model: "TV-5", category: "Television"),
    ]

    func search(_ query: String) async throws -> [ReadyWareMatch] {
      try await Task.sleep(nanoseconds: 250_000_000)
      if query.lowercased() == "offline" { throw URLError(.notConnectedToInternet) }
      return records.filter {
        [$0.name, $0.category].contains { $0.searchKey.contains(query.searchKey) }
      }
    }

    func remote(id: String) async throws -> (match: ReadyWareMatch, harmonyJSON: Data) {
      guard let item = records.first(where: { $0.id == id }) else {
        throw URLError(.fileDoesNotExist)
      }
      let names = id == "screen" ? ["PowerOn", "Input"] : ["Play", "Pause", "Eject"]
      let rows = names.enumerated().map { i, name in
        ["name": name, "raw": "0000 006D 0001 0000 001\(i) 00AD"]
      }
      return (item, try JSONSerialization.data(withJSONObject: ["commands": rows]))
    }
  }
#endif
