include!("../input_art_build.rs");
fn main() {
    // Staged source trees must carry the Swift import as well as the Rust library.
    for path in ["include/hng_input.h", "include/module.modulemap"] {
        println!("cargo:rerun-if-changed={path}");
        assert!(std::path::Path::new(path).is_file(), "Missing {path}");
    }
    input_image();
}
