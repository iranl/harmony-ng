import Foundation
import Testing
@testable import AppleHubKit

@Test func hubErrorsPreserveRetryInformation() {
    let payload = Data(#"{"error":"Slow down","retry_after":17}"#.utf8)
    let denial = HubError.response(429, data: payload)
    #expect(denial == .rateLimited(retryAfter: 17, message: "Slow down"))
    #expect(denial.localizedDescription == "Slow down")
    #expect(denial.statusCode == 429)
    #expect(HubError.response(429, data: Data(#"{"retry_after":17}"#.utf8)).localizedDescription.contains("17"))
    for value in ["false", "-1", "0", "1.25", #""7""#] {
        let error = HubError.response(429, data: Data("{\"retry_after\":\(value)}".utf8))
        #expect(error == .rateLimited(retryAfter: nil, message: nil))
    }
    #expect(HubError.response(409, data: payload) == .server(status: 409, message: "Slow down"))
    #expect(HubError.activityChanged.statusCode == nil)
    #expect(HubError.response(401, data: payload, signingIn: true) == .invalidLogin)
    #expect(HubError.response(401, data: payload) == .unauthorized)
    #expect(HubError.response(403, data: payload) == .http(403))
    #expect(HubError.response(504, data: payload).localizedDescription == HubError.unavailable)
}

@Test func unstructuredErrorPagesAreNeverShown() {
    for text in ["<html>Proxy error</html>", #"{"error":"bad\nheader"}"#,
                 #"{"error":false}"#, String(repeating: "x", count: 8193)] {
        #expect(HubError.response(400, data: Data(text.utf8)) == .http(400))
    }
}
