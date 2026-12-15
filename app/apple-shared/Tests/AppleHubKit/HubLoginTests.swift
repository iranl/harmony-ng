import Testing
@testable import AppleHubKit

@Test func passwordOnlyFillKeepsCurrentUser() {
    var form = HubLogin()
    #expect(form.username == "admin")
    #expect(!form.isComplete)
    let passwordOnly = form.fill(username: "", password: " 0✓ ")
    #expect(passwordOnly)
    #expect(form.isComplete)
    #expect(form.username == "admin")
    #expect(form.password == " 0✓ ")
    form.username = "guest"
    let next = form.fill(username: "", password: "another")
    #expect(next)
    #expect(form.username == "guest")
}

@Test func selectingAnotherAccountReplacesBothFields() {
    var form = HubLogin()
    form.password = "previous"
    let switched = form.fill(username: "operator", password: "replacement")
    #expect(switched)
    #expect(form.username == "operator")
    #expect(form.password == "replacement")
    let empty = form.fill(username: "admin", password: "")
    #expect(!empty)
    #expect(form.username == "operator")
    #expect(form.password == "replacement")
    form = HubLogin()
    #expect(form.username == "admin")
    #expect(form.password.isEmpty)
}

@Test func validatesEmailUsernamesAndLengthLimits() {
    #expect(HubLogin.validUsername("admin"))
    #expect(HubLogin.validUsername(" user+home@example.com "))
    #expect(HubLogin.validUsername(String(repeating: "a", count: 31)))
    #expect(!HubLogin.validUsername(""))
    #expect(!HubLogin.validUsername("bad:name"))
    #expect(!HubLogin.validUsername("has space"))
    #expect(!HubLogin.validUsername(String(repeating: "a", count: 32)))

    var form = HubLogin()
    let filled = form.fill(username: " user+home@example.com ", password: "pw")
    #expect(filled)
    #expect(form.username == "user+home@example.com")

    let keychain = HubKeychain(service: "test.service")
    #expect(keychain.key(forUnitID: "hub-01") == "unit:hub-01")
}

@Test func rememberedUnitMustMatchCurrentAddress() async {
    let id = "12345678901234-123456"
    #expect(HubBinding.factoryID(id) == id)
    for malformed in ["unknown", "", "12345678901234-12345x", "12345678901234.123456"] {
        #expect(HubBinding.factoryID(malformed) == nil)
    }
    #expect(HubBinding.matches("harmony-ng-\(id).local", unit: id) { _ in [] })
    #expect(HubBinding.matches("192.0.2.2", unit: id) { _ in ["192.0.2.2"] })
    #expect(!HubBinding.matches("192.0.2.1", unit: id) { _ in ["192.0.2.2"] })
    #expect(!HubBinding.matches("192.0.2.1", unit: id) { _ in [] })
    #expect(!HubBinding.matches("192.0.2.1", unit: id) { _ in ["192.0.2.1","192.0.2.2"] })
}
