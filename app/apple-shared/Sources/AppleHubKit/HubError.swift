import Foundation

public enum HubError: LocalizedError, Equatable {
    case invalidAddress, unauthorized, http(Int), invalidResponse, rejected(String)
    case sessionActive, accessInProgress, alreadyObserving
    case unsupportedRoute, activityChanged, sessionReplaced, hubChanged, invalidLogin
    case server(status: Int, message: String)
    case rateLimited(retryAfter: Int?, message: String?)

    public var statusCode: Int? {
        switch self {
        case .http(let code), .server(let code, _): code
        case .rateLimited: 429
        case .invalidLogin, .unauthorized: 401
        default: nil
        }
    }

    public static let unavailable = "Hub unavailable. Check your connection and try again."

    public static func isUnavailable(_ error: Error) -> Bool {
        if let code = (error as? HubError)?.statusCode, (502...504).contains(code) { return true }
        if let url = error as? URLError {
            switch url.code {
            case .notConnectedToInternet, .networkConnectionLost, .timedOut, .cannotFindHost,
                 .cannotConnectToHost, .dnsLookupFailed, .dataNotAllowed:
                return true
            default: break // Preserve specific trust and configuration errors.
            }
        }
        return false
    }

    public static func message(for error: Error) -> String {
        isUnavailable(error) ? unavailable : error.localizedDescription
    }

    public var errorDescription: String? {
        switch self {
        case .alreadyObserving: "This session is already listening for Hub updates."
        case .sessionActive: "Sign out before changing accounts."
        case .accessInProgress: "Wait for the current sign-in or sign-out to finish."
        case .unsupportedRoute: "This operation is unavailable for the selected Hub or remote."
        case .activityChanged: "The activity changed. Refresh it before setting a timer."
        case .sessionReplaced: "The Hub connection changed."
        case .hubChanged: "The Hub identity changed. Select your Hub again."
        case .invalidLogin: "Check your username and password."
        case .server(_, let reason): reason
        case .rateLimited(let delay, let reason):
            if let reason { reason }
            else if let delay { "Too many requests. Try again in \(delay) seconds." }
            else { "Too many requests. Try again later." }
        case .invalidAddress: "Enter a Hub host name or IP address, optionally followed by a port."
        case .unauthorized: "Sign in again. Your Hub session ended."
        case .http(403): "Administrator required. Sign in as a Hub administrator to make this change."
        case .http(502...504): Self.unavailable
        case .http(let code): "The Hub returned HTTP \(code)."
        case .invalidResponse: "Unexpected response. Check the Hub address and firmware."
        case .rejected(let reason): reason
        }
    }
}

extension HubError {
    // Parse the small error envelope only. Never include response dumps, URLs or headers.
    static func response(_ status: Int, data: Data, signingIn: Bool = false) -> HubError {
        if status == 401 { return signingIn ? .invalidLogin : .unauthorized }
        if status == 403 || (502...504).contains(status) { return .http(status) }
        let body = data.count <= 8192 ? (try? JSONSerialization.jsonObject(with: data) as? Object) : nil
        let reason = message(in: body)
        if status == 429 {
            let number = body?["retry_after"] as? NSNumber
            let delay = number.flatMap { value -> Int? in
                guard CFGetTypeID(value) != CFBooleanGetTypeID(),
                      let seconds = value as? Int, seconds > 0 else { return nil }
                return seconds
            }
            return .rateLimited(retryAfter: delay, message: reason)
        }
        if let reason { return .server(status: status, message: reason) }
        return .http(status)
    }

    static func message(in body: Object?) -> String? {
        guard let raw = body?["error"] as? String, raw.utf8.count <= 512 else { return nil }
        let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, text.rangeOfCharacter(from: .controlCharacters) == nil else { return nil }
        return text
    }
}
