import Foundation

/// App-side contract for a single search and an explicit selection. Only IR results
/// belong here. An adapter normalizes a selected profile to our existing import format.
public protocol ReadyWareCatalog: Sendable {
  var sampleHint: String? { get }
  func search(_ query: String) async throws -> [ReadyWareMatch]
  func remote(id: String) async throws -> (match: ReadyWareMatch, harmonyJSON: Data)
}

extension ReadyWareCatalog {
  public var sampleHint: String? { nil }
}

public struct ReadyWareMatch: Identifiable, Equatable, Sendable {
  public let id: String
  let brand: String
  let model: String
  let category: String

  public init(id: String, brand: String, model: String, category: String) {
    self.id = id
    self.brand = brand.trimmed
    self.model = model.trimmed
    self.category = category.trimmed
  }

  var name: String { "\(brand) \(model)" }
  var plan: Plan { Plan(name: name.validLabel ? name : model, brand: brand, model: model) }
}

extension ReadyWare {
  // UI limits, independent of the eventual service contract.
  static func matches(_ query: String, in catalog: any ReadyWareCatalog) async throws
    -> [ReadyWareMatch]
  {
    let term = query.trimmed
    guard term.validLabel, term.count <= 80 else {
      throw LibraryError("Enter a shorter brand or model.")
    }
    let results = try await catalog.search(term)
    try Task.checkCancellation()
    guard results.count <= 50, Set(results.map(\.id)).count == results.count,
      results.allSatisfy({
        $0.id.validLabel && $0.brand.validLabel && $0.model.validLabel
          && $0.category.validLabel
      })
    else { throw LibraryError("Couldn’t verify these results.") }
    return results
  }

  static func profile(for item: ReadyWareMatch, in catalog: any ReadyWareCatalog) async throws
    -> Profile
  {
    let detail = try await catalog.remote(id: item.id)
    try Task.checkCancellation()
    guard detail.match == item else {
      throw LibraryError("The selected remote changed. Search again.")
    }
    return try Profile(detail.harmonyJSON)
  }
}
