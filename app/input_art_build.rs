pub fn input_image() {
    use sha2::{Digest, Sha256};
    use std::{fs, path::PathBuf};
    let dir = PathBuf::from("../../plugins/ps3-bd-remote");
    let load = |name: &str| -> serde_json::Value {
        let path = dir.join(name);
        println!("cargo:rerun-if-changed={}", path.display());
        serde_json::from_slice(&fs::read(path).expect("input plugin metadata")).unwrap()
    };
    let manifest = load("manifest.json");
    let art = load("artwork.json");
    let def = &manifest["remote_definition"];
    let photo = std::env::var_os("HNG_REMOTE_PHOTOS")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("../gpui-ios/assets/products"))
        .join("ps3-bd.png");
    println!("cargo:rerun-if-changed={}", photo.display());
    let photo = photo
        .canonicalize()
        .expect("supply the PS3 remote PNG via HNG_REMOTE_PHOTOS");
    let png = fs::read(&photo).unwrap();
    let hash = format!("{:x}", Sha256::digest(&png));
    assert!(png.starts_with(b"\x89PNG\r\n\x1a\n") && png.len() <= 512 * 1024);
    assert_eq!(
        hash, "2c73f0ca9bb5bd5364d181706339d00a680a27867dd8a0b9cc3fb352f6539224",
        "Unregistered input image"
    );
    assert_eq!(art["sha256"], hash);
    assert_eq!(def["mapper"]["image"], hash);
    let w = art["width"].as_u64().unwrap();
    let h = art["height"].as_u64().unwrap();
    assert!((1..=4096).contains(&w) && (1..=4096).contains(&h));
    assert_eq!(
        u32::from_be_bytes(png[16..20].try_into().unwrap()) as u64 * h,
        u32::from_be_bytes(png[20..24].try_into().unwrap()) as u64 * w
    );
    let spots = art["hotspots"].as_object().unwrap();
    let buttons = def["buttons"].as_object().unwrap();
    assert_eq!((w, h, spots.len()), (170, 690, 51));
    assert_eq!(spots.len(), buttons.len());
    let mut seen = std::collections::BTreeSet::new();
    let mut code=format!("pub const WIDTH:u16={w};pub const HEIGHT:u16={h};pub const HASH:&str={hash:?};pub const PS3:&[(&str,u16,u16)]=&[");
    for button in buttons.values() {
        let key = button.as_str().unwrap();
        let pos = &spots[key];
        let x = pos[0].as_u64().unwrap();
        let y = pos[1].as_u64().unwrap();
        assert!(x > 0 && x < w && y > 0 && y < h && seen.insert((x, y)));
        code.push_str(&format!("({key:?},{x},{y}),"));
    }
    code.push_str("];");
    fs::write(
        PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("input_art.rs"),
        code,
    )
    .unwrap();
    println!("cargo:rustc-env=PS3_INPUT_IMAGE={}", photo.display());
}
