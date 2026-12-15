include!("../../input_art_build.rs");
fn main() {
    std::env::set_current_dir("../../desktop").unwrap();
    let photos = std::fs::canonicalize("../gpui-ios/assets/products").unwrap();
    std::env::set_var("HNG_REMOTE_PHOTOS", &photos);
    println!("cargo:rustc-check-cfg=cfg(remote_photos)");
    println!("cargo:rustc-cfg=remote_photos");
    println!("cargo:rustc-env=REMOTE_PHOTO_DIR={}", photos.display());
    input_image();
}
