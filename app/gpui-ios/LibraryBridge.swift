import SwiftUI

#if os(iOS)
  import UIKit
#else
  import AppKit
#endif

typealias Callback =
  @convention(c) (UnsafeMutableRawPointer, UnsafePointer<CChar>, UnsafePointer<CChar>?) ->
  UnsafeMutablePointer<CChar>?
typealias Release = @convention(c) (UnsafeMutableRawPointer) -> Void

// The opaque handle owns a single Hub clone in Rust. Keep it until both the sheet
// and any outstanding background request release the session.
private final class LibrarySession: @unchecked Sendable {
  let handle: UnsafeMutableRawPointer
  let exchange: Callback
  let release: Release

  init(
    _ handle: UnsafeMutableRawPointer, _ exchange: @escaping Callback, _ release: @escaping Release
  ) {
    self.handle = handle
    self.exchange = exchange
    self.release = release
  }
  deinit { release(handle) }

  func request(_ route: String, _ data: Data?) async throws -> Data {
    try await Task.detached(priority: .userInitiated) { [self] in
      let json = data.map { String(decoding: $0, as: UTF8.self) }
      guard let answer = exchange(handle, route, json) else {
        throw LibraryError("Hub request failed.")
      }
      defer { free(answer) }
      let result = Data(bytes: answer, count: strlen(answer))
      if let message = (try JSONSerialization.jsonObject(with: result) as? [String: Any])?["error"]
        as? String, !message.isEmpty
      {
        throw LibraryError(message)
      }
      return result
    }.value
  }
}

@_cdecl("hng_device_library")
@MainActor func openLibrary(
  _ slot: Int32,
  _ handle: UnsafeMutableRawPointer, _ exchange: @escaping Callback, _ release: @escaping Release
) {
  let session = LibrarySession(handle, exchange, release)
  #if os(iOS)
    guard
      let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
        .first(where: { $0.activationState == .foregroundActive }),
      let parent = scene.windows.first(where: \.isKeyWindow)?.rootViewController,
      parent.presentedViewController == nil
    else { return }
    var catalog: (any ReadyWareCatalog)?
    #if LIBRARY_SIMULATOR
      if ProcessInfo.processInfo.environment["HNG_LIBRARY_PREVIEW"] == "readyware" {
        catalog = DeviceLibraryView.sampleCatalog
      }
    #endif
    let close = { [weak parent] in parent?.dismiss(animated:true); return }
    let content = slot < 0
      ? AnyView(DeviceLibraryView(request:session.request, readyWare:catalog,close:close))
      : AnyView(InputMapper(slot:Int(slot),request:session.request,close:close))
    let sheet = UIHostingController(rootView:content)
    sheet.modalPresentationStyle = slot < 0 ? .formSheet : .pageSheet
    sheet.isModalInPresentation = true
    sheet.overrideUserInterfaceStyle = .dark
    parent.present(sheet, animated: true)
  #else
    guard let parent = NSApp.keyWindow, parent.attachedSheet == nil else { return }
    let sheet = NSPanel(
      contentRect: NSRect(x: 0, y: 0, width: slot < 0 ? 560:850, height: slot < 0 ? 590:680),
      styleMask: [.titled, .fullSizeContentView], backing: .buffered, defer: false)
    sheet.titleVisibility = .hidden
    sheet.titlebarAppearsTransparent = true
    let close = { [weak parent,weak sheet] in if let sheet { parent?.endSheet(sheet) } }
    let content = slot < 0
      ? AnyView(DeviceLibraryView(request:session.request,close:close))
      : AnyView(InputMapper(slot:Int(slot),request:session.request,close:close))
    sheet.contentView = NSHostingView(rootView:content.frame(width:slot < 0 ? 560:850,height:slot < 0 ? 590:680))
    parent.beginSheet(sheet)
  #endif
}

// Only fixed, user-facing status text crosses the accessibility bridge.
@_cdecl("hng_announce_status")
@MainActor func announceHubStatus(_ text: UnsafePointer<CChar>) {
  let message = String(cString: text)
  #if os(iOS)
    UIAccessibility.post(notification: .announcement, argument: message)
  #else
    if let window = NSApp.keyWindow {
      NSAccessibility.post(element: window, notification: .announcementRequested,
        userInfo: [.announcement: message, .priority: NSAccessibilityPriorityLevel.high.rawValue])
    }
  #endif
}
