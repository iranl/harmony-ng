fn main() {
    println!("cargo:rustc-check-cfg=cfg(desktop_owner)");
    // Share the desktop owner preflight and one-use backup consent. Android
    // supplies its own document picker and Keystore-backed SSH key adapter.
    if std::env::var_os("CARGO_FEATURE_OWNER_SETUP").is_some()
        && std::env::var_os("CARGO_FEATURE_UPGRADE_ONLY").is_none()
    {
        println!("cargo:rustc-cfg=desktop_owner");
    }
    println!("cargo:rustc-check-cfg=cfg(remote_photos)");
    println!("cargo:rustc-cfg=remote_photos");
    println!("cargo:rustc-env=HNG_SETUP_DISPLAY_VERSION=0.60");
}
