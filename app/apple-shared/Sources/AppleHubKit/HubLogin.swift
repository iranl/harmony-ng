import Foundation

/// Kept in the login form only. A password-only fill preserves the editable account.
public struct HubLogin: Sendable {
    public static let maxUsernameBytes = 31
    public var username = "admin"
    public var password = ""
    public init() {}
    public var isComplete: Bool {
        !username.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && !password.isEmpty
    }

    public static func validUsername(_ raw: String) -> Bool {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.utf8.count <= maxUsernameBytes else { return false }
        return trimmed.utf8.allSatisfy { b in
            (b >= UInt8(ascii: "A") && b <= UInt8(ascii: "Z"))
                || (b >= UInt8(ascii: "a") && b <= UInt8(ascii: "z"))
                || (b >= UInt8(ascii: "0") && b <= UInt8(ascii: "9"))
                || b == UInt8(ascii: "_")
                || b == UInt8(ascii: ".")
                || b == UInt8(ascii: "@")
                || b == UInt8(ascii: "+")
                || b == UInt8(ascii: "-")
        }
    }

    @discardableResult
    public mutating func fill(username: String, password: String) -> Bool {
        guard !password.isEmpty else { return false }
        let trimmed = username.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { self.username = trimmed }
        self.password = password
        return true
    }
}
