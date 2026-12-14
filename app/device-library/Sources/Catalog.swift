import Foundation

struct LibraryError: LocalizedError {
  let errorDescription: String?
  init(_ message: String) { errorDescription = message }
}

extension String {
  var trimmed: String { trimmingCharacters(in: .whitespacesAndNewlines) }
  var validLabel: Bool {
    !trimmed.isEmpty && utf8.count <= 96
      && rangeOfCharacter(from: .controlCharacters.union(CharacterSet(charactersIn: "<>"))) == nil
  }
  var searchKey: String {
    lowercased().filter { $0.isLetter || $0.isNumber }
  }
}

struct Signal: Equatable {
  let name: String
  let raw: String

  // Only learned, modulated Pronto. Never forward a source command, URL, macro or device ID.
  init?(_ name: String?, _ code: String?) {
    guard let name = name?.trimmed, name.validLabel,
      let code, code.utf8.count < 16384
    else { return nil }
    let words = code.split(whereSeparator: \.isWhitespace)
    guard words.count >= 6, words[0] == "0000",
      words.allSatisfy({ $0.utf8.count == 4 && $0.allSatisfy(\.isHexDigit) }),
      let carrier = Int(words[1], radix: 16), (16...1024).contains(carrier),
      let intro = Int(words[2], radix: 16), let repeats = Int(words[3], radix: 16),
      intro + repeats > 0, words.count == 4 + 2 * (intro + repeats),
      !words.dropFirst(4).contains("0000")
    else { return nil }
    self.name = name
    raw = words.joined(separator: " ").uppercased()
  }
}

struct Profile {
  let commands: [Signal]
  let skipped: Int
  static let limit = 4_000_000

  func missing(from target: Equipment?) -> [Signal] {
    commands.filter { target?.codes[$0.name.lowercased()] == nil }
  }

  init(_ data: Data, archive: Bool = false) throws {
    guard data.count <= Self.limit,
      let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
    else {
      throw LibraryError("Choose a HarmonyNG JSON export under 4 MB.")
    }
    let rows = object["commands"] as? [Any] ?? [object]
    var seen = Set<String>()
    var valid = [Signal]()
    for case let row as [String: Any] in rows {
      guard let signal = Signal(row["name"] as? String, row[archive ? "pronto" : "raw"] as? String),
        seen.insert(signal.name.lowercased()).inserted
      else { continue }
      valid.append(signal)
    }
    guard !valid.isEmpty else {
      throw LibraryError(
        "No compatible infrared commands. Try another model or a HarmonyNG batch export.")
    }
    commands = valid
    skipped = rows.count - valid.count
  }
}

enum ReadyWare {
  static func finder(_ query: String) -> URL {
    var url = URLComponents(string: "https://readyware.net/signal-editor.html#finder")!
    if !query.trimmed.isEmpty {
      url.queryItems = [URLQueryItem(name: "q", value: String(query.trimmed.prefix(80)))]
      url.percentEncodedQuery = url.percentEncodedQuery?.replacingOccurrences(of: "+", with: "%2B")
    }
    return url.url!
  }

  static func read(_ url: URL) throws -> Profile {
    guard url.isFileURL else { throw LibraryError("Choose a local JSON file.") }
    let scoped = url.startAccessingSecurityScopedResource()
    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
    let file = try FileHandle(forReadingFrom: url)
    defer { try? file.close() }
    return try Profile(file.read(upToCount: Profile.limit + 1) ?? Data())
  }
}

struct Entry: Identifiable {
  let id: String
  let name: String
  let detail: String
  let key: String

  init(_ id: String, _ name: String, _ detail: String) {
    self.id = id
    self.name = name.trimmed
    self.detail = detail
    key = name.searchKey
  }

  static func matches(_ list: [Entry], _ query: String) -> [Entry] {
    let term = query.searchKey
    guard !term.isEmpty else { return list }
    var exact = [Entry]()
    var prefix = [Entry]()
    var other = [Entry]()
    for item in list {
      if item.key == term {
        exact.append(item)
      } else if item.key.hasPrefix(term) {
        prefix.append(item)
      } else if item.key.contains(term) {
        other.append(item)
      }
    }
    return exact + prefix + other
  }
}

struct Archive {
  struct Manifest: Decodable {
    let generated: String
    let schemaVersion: Int
  }
  struct Brand: Decodable {
    let n: String
    let s: String
    let c: Int
  }
  struct Model: Decodable {
    let m: String?
    let f: String
    let id: Int
  }
  struct Record: Decodable {
    let codeset: String?
    let globalDeviceId: Int
  }

  let fetch: (URL) async throws -> Data
  init(fetch: @escaping (URL) async throws -> Data) { self.fetch = fetch }
  init(onCached: @escaping @MainActor () -> Void) {
    fetch = { url in try await Self.download(url, onCached: onCached) }
  }

  // Revalidate every visit. Only public archive documents enter this cache.
  private static let cache = URLCache(
    memoryCapacity: 4 << 20, diskCapacity: 40 << 20, diskPath: "HarmonyIR")
  static func download(_ url: URL, onCached: @MainActor () -> Void) async throws -> Data {
    let request = URLRequest(
      url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 15)
    do {
      let (file, response) = try await URLSession.shared.download(for: request)
      guard (response as? HTTPURLResponse)?.statusCode == 200,
        response.url?.host == url.host,
        let size = try file.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= Profile.limit
      else {
        throw LibraryError("Archive entry unavailable. Refresh the archive or try another model.")
      }
      let data = try Data(contentsOf: file)
      _ = try JSONSerialization.jsonObject(with: data)
      cache.storeCachedResponse(CachedURLResponse(response: response, data: data), for: request)
      return data
    } catch let error as URLError where error.code != .cancelled {
      guard let cached = cache.cachedResponse(for: request) else { throw error }
      await onCached()
      return cached.data
    }
  }

  func read(_ path: String) async throws -> Data {
    let parts = path.components(separatedBy: "/")
    guard
      parts.allSatisfy({
        !$0.isEmpty && $0 != ".." && $0 != "."
          && $0.utf8.allSatisfy {
            (48...57).contains($0) || (65...90).contains($0) || (97...122).contains($0)
              || [45, 46, 95].contains($0)
          }
      }), path.hasSuffix(".json")
    else { throw LibraryError("Invalid archive path.") }
    return try await fetch(
      URL(
        string: "https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/")!
        .appendingPathComponent(path))
  }

  func index() async throws -> (String, [Entry]) {
    let decoder = JSONDecoder()
    let info = try decoder.decode(Manifest.self, from: await read("manifest.json"))
    guard info.schemaVersion == 2 else {
      throw LibraryError("This archive format needs an app update.")
    }
    let brands = try decoder.decode([Brand].self, from: await read("index.json"))
    return (info.generated, brands.map { Entry($0.s, $0.n, "\($0.c.formatted()) models") })
  }

  func models(_ brand: Entry) async throws -> [Entry] {
    let models = try JSONDecoder().decode(
      [Model].self, from: await read("devices/\(brand.id)/index.json"))
    return models.map { Entry($0.f, $0.m?.trimmed.nonEmpty ?? "Model #\($0.id)", "#\($0.id)") }
  }

  func profile(_ brand: Entry, _ model: Entry) async throws -> Profile {
    let record = try JSONDecoder().decode(
      Record.self, from: await read("devices/\(brand.id)/\(model.id)"))
    guard "#\(record.globalDeviceId)" == model.detail,
      let path = record.codeset, path.hasPrefix("codesets/")
    else {
      throw LibraryError("No IR codes for this model. Try another model or search ReadyWare.")
    }
    return try Profile(await read(path), archive: true)
  }
}

extension String {
  var nonEmpty: String? { isEmpty ? nil : self }
}
