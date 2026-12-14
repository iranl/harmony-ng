//! For the iOS simulator, links the app's entitlements into the binary (`__TEXT,__entitlements`),
//! as Xcode does: the simulator reads them from there, and without the Keychain access group the
//! app cannot keep its sign-in token. Device builds get theirs from `codesign` instead.

fn main() {
    println!("cargo:rerun-if-changed=ios/simulator.entitlements");
    let target = std::env::var("TARGET").unwrap_or_default();
    if target.contains("apple-ios") {
        device_library(&target);
        println!("cargo:rustc-link-arg-bins=-Wl,-weak_framework,Matter");
    }
    if target.ends_with("apple-darwin") {
        device_library(&target);
    }
    if target.ends_with("apple-ios-sim") {
        let dir = std::env::var("CARGO_MANIFEST_DIR").unwrap();
        println!(
            "cargo:rustc-link-arg-bins=-Wl,-sectcreate,__TEXT,__entitlements,{dir}/ios/simulator.entitlements"
        );
    }
}

// Cargo links the final executable, including the shared SwiftUI device picker.
include!("../apple_library_build.rs");
