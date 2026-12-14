fn device_library(target: &str) {
    use std::{path::PathBuf, process::Command};
    let sim = target.ends_with("-sim") || target.starts_with("x86_64");
    let mac = target.ends_with("apple-darwin");
    let platform = if mac {
        "macosx"
    } else if sim {
        "iphonesimulator"
    } else {
        "iphoneos"
    };
    let arch = if target.starts_with("x86_64") {
        "x86_64"
    } else {
        "arm64"
    };
    let suffix = if sim { "-simulator" } else { "" };
    let xcrun = |args: &[&str]| {
        let out = Command::new("xcrun").args(args).output().unwrap();
        assert!(out.status.success());
        PathBuf::from(String::from_utf8(out.stdout).unwrap().trim())
    };
    let sdk = xcrun(&["--sdk", platform, "--show-sdk-path"]);
    let swift = xcrun(&["--find", "swiftc"]);
    let object = PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("library.o");
    let sources = "../device-library/Sources";
    println!("cargo:rerun-if-changed={sources}");
    println!("cargo:rerun-if-changed=../input-editor/include");
    println!("cargo:rerun-if-changed=../gpui-ios/LibraryBridge.swift");
    let mut compiler = Command::new(&swift);
    compiler
        .args([
            "-parse-as-library",
            "-I",
            "../input-editor/include",
            "-whole-module-optimization",
            "-emit-object",
            "-module-name",
            "DeviceLibrary",
            "-target",
        ])
        .arg(if mac {
            format!("{arch}-apple-macosx12.0")
        } else {
            format!("{arch}-apple-ios15.0{suffix}")
        })
        .arg("-sdk")
        .arg(&sdk)
        .arg("-o")
        .arg(&object)
        .arg("../gpui-ios/LibraryBridge.swift");
    if std::env::var("PROFILE").unwrap() == "release" {
        compiler.arg("-O");
    } else if sim && !mac {
        compiler.arg("-DLIBRARY_SIMULATOR");
    }
    for file in std::fs::read_dir(sources).unwrap().flatten() {
        if file.path().extension().is_some_and(|ext| ext == "swift") {
            compiler.arg(file.path());
        }
    }
    assert!(
        compiler.status().unwrap().success(),
        "Swift device library failed"
    );
    let libs = swift
        .parent()
        .unwrap()
        .parent()
        .unwrap()
        .join("lib/swift")
        .join(platform);
    println!("cargo:rustc-link-search=native={}", libs.display());
    println!(
        "cargo:rustc-link-search=native={}/usr/lib/swift",
        sdk.display()
    );
    println!("cargo:rustc-link-arg={}", object.display());
    // Rust omits Clang's default libraries. Optimized Swift availability checks
    // use __isPlatformVersionAtLeast from compiler-rt on physical devices.
    let runtime = if mac {
        "osx"
    } else if sim {
        "iossim"
    } else {
        "ios"
    };
    let clang = xcrun(&["clang", "-print-resource-dir"])
        .join("lib/darwin")
        .join(format!("libclang_rt.{runtime}.a"));
    println!("cargo:rustc-link-arg={}", clang.display());
    println!("cargo:rustc-link-arg=-Wl,-rpath,/usr/lib/swift");
}
