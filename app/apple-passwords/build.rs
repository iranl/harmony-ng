fn main() {
    println!("cargo:rerun-if-changed=src/Passwords.m");
    cc::Build::new()
        .file("src/Passwords.m")
        .flag("-fobjc-arc")
        .flag("-fblocks")
        .compile("hng_passwords");
    println!("cargo:rustc-link-lib=framework=AuthenticationServices");
    println!("cargo:rustc-link-lib=framework=Foundation");
    match std::env::var("CARGO_CFG_TARGET_OS").as_deref() {
        Ok("ios") => println!("cargo:rustc-link-lib=framework=UIKit"),
        Ok("macos") => println!("cargo:rustc-link-lib=framework=AppKit"),
        _ => panic!("Only use the password picker on iOS or macOS"),
    }
}
