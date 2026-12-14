import AuthenticationServices
import SwiftUI

/// A Passwords entry can be saved for this URL. Apple matches the host via
/// webcredentials. Nothing in the authentication flow loads this page.
public let hubPasswordSite = "https://harmony-ng.downwithmusk.ca/"

/// Kept in the login form only. A password-only fill preserves the editable account.
public struct HubLogin {
    public static let maxUsernameBytes = 63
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

/// A user-initiated alternative to the native keyboard's AutoFill menu. On tvOS
/// Authentication Services presents the nearby-device sign-in sheet. Selecting
/// a credential fills the form, leaving the destination and remember choice visible.
public struct HubPasswordButton: View {
    #if os(watchOS)
    @Environment(\.scenePhase) private var scenePhase
    #endif
    @StateObject private var request = PasswordRequest()
    @Binding private var login: HubLogin
    private let origin: String
    private let onFill: () -> Void
    private let onFailure: (String) -> Void

    public init(origin: String, login: Binding<HubLogin>, onFill: @escaping () -> Void = {},
                onFailure: @escaping (String) -> Void) {
        self.origin = origin
        _login = login
        self.onFill = onFill
        self.onFailure = onFailure
    }

    public var body: some View {
        Button {
            request.start { result in
                switch result {
                case .success(let credential):
                    if login.fill(username: credential.user, password: credential.password) {
                        onFill()
                    } else {
                        onFailure(PasswordRequest.help)
                    }
                case .failure:
                    onFailure(PasswordRequest.help)
                }
            }
        } label: {
            #if os(tvOS)
            Label("AutoFill with iPhone", systemImage: "iphone")
            #else
            Label("AutoFill", systemImage: "key.fill")
            #endif
        }
        .disabled(request.pending)
        #if os(watchOS)
        .onChange(of: scenePhase) { _, phase in
            if phase == .background { request.stop() }
        }
        #else
        .background(WindowReader(request: request))
        #endif
        .onChange(of: origin) { _, _ in request.stop() }
        .onDisappear { request.stop() }
    }
}

@MainActor
private final class PasswordRequest: NSObject, ObservableObject, ASAuthorizationControllerDelegate {
    static let help = "Save your Hub login in your password manager for \(hubPasswordSite) or enter it in the Password field."
    #if os(macOS)
    weak var view: NSView?
    #elseif !os(watchOS)
    weak var view: UIView?
    #endif
    @Published private(set) var pending = false
    private var controller: ASAuthorizationController?
    private var completion: ((Result<ASPasswordCredential, Error>) -> Void)?

    func start(_ completion: @escaping (Result<ASPasswordCredential, Error>) -> Void) {
        guard controller == nil else { return }
        #if !os(watchOS)
        guard let window = view?.window else { return completion(.failure(HubError.invalidResponse)) }
        #endif
        let next = ASAuthorizationController(authorizationRequests: [ASAuthorizationPasswordProvider().createRequest()])
        self.completion = completion
        controller = next
        pending = true
        next.delegate = self
        #if !os(watchOS)
        presenter = Presenter(window)
        next.presentationContextProvider = presenter
        #endif
        next.performRequests()
    }

    #if !os(watchOS)
    // A request belongs to this form's window, even when other windows are open.
    private var presenter: Presenter?
    @MainActor
    private final class Presenter: NSObject, ASAuthorizationControllerPresentationContextProviding {
        let window: ASPresentationAnchor
        init(_ window: ASPresentationAnchor) { self.window = window }
        func presentationAnchor(for controller: ASAuthorizationController) -> ASPresentationAnchor { window }
    }
    #endif

    func stop() {
        #if os(watchOS)
        // watchOS owns the presentation. Detach the old request's delegate
        // so a late selection can never populate a replacement sign-in form.
        reset()
        #else
        let old = controller
        reset()
        if #available(tvOS 18, *) { old?.cancel() }
        #endif
    }

    private func reset() {
        controller?.delegate = nil
        #if !os(watchOS)
        controller?.presentationContextProvider = nil
        presenter = nil
        #endif
        controller = nil
        completion = nil
        pending = false
    }

    func authorizationController(controller: ASAuthorizationController, didCompleteWithAuthorization result: ASAuthorization) {
        guard controller === self.controller else { return }
        let callback = completion
        reset()
        if let credential = result.credential as? ASPasswordCredential {
            callback?(.success(credential))
        } else {
            callback?(.failure(HubError.invalidResponse))
        }
    }

    func authorizationController(controller: ASAuthorizationController, didCompleteWithError error: Error) {
        guard controller === self.controller else { return }
        let callback = completion
        reset()
        if (error as? ASAuthorizationError)?.code != .canceled { callback?(.failure(error)) }
    }
}

#if os(macOS)
private struct WindowReader: NSViewRepresentable {
    let request: PasswordRequest
    func makeNSView(context: Context) -> NSView { NSView() }
    func updateNSView(_ view: NSView, context: Context) { request.view = view }
}
#elseif !os(watchOS)
private struct WindowReader: UIViewRepresentable {
    let request: PasswordRequest
    func makeUIView(context: Context) -> UIView { UIView() }
    func updateUIView(_ view: UIView, context: Context) { request.view = view }
}
#endif
