//! Offline preview. The Hub, inventory, memory and size readings are fictional.
mod catalog;
use gpui::{
    prelude::*, px, size, App, Bounds, Focusable, TitlebarOptions, WindowBounds, WindowOptions,
};
use hng_core::plugin_contract::Access;
use hng_core::plugin_measurements::{Channel, Record};
use hng_core::plugins::Release;
use hng_desktop_views::{PluginLibrary, Report, Target};
use serde_json::{json, Value};

fn manifests() -> Value {
    serde_json::from_str(include_str!(
        "../../core/tests/fixtures/plugin-manifests-v1.json"
    ))
    .unwrap()
}

fn inventory() -> Value {
    let m = manifests();
    json!({"ok":true, "plugins":[
        {"id":"desk-lamp","name":"Studio lamp","description":"Set a warm light for a movie or a late listening session.","version":"1.0.0","running":true,"enabled":true,
         "stopped":false,"compatible":true,"size_bytes":49152,"manifest":m["device"]},
        {"id":"studio-keypad","name":"Studio keypad","description":"Assign Cue and Hold to your favorite activities.","version":"2.1.0","running":true,"enabled":true,
         "stopped":false,"compatible":true,"size_bytes":4096,"manifest":m["remote"]},
        {"id":"screen","name":"Projector","description":"Older device plugin. Review the new manifest requirements.","version":"1.1","running":false,"enabled":true,
         "stopped":true,"compatible":true,"size_bytes":163840,"manifest":{}}
    ],"storage":{"total_bytes":8388608,"free_bytes":786432}})
}

fn main() {
    let mode = std::env::args().nth(1);
    gpui_platform::application().run(move |cx: &mut App| {
        let bounds = Bounds::centered(None, size(px(1120.), px(864.)), cx);
        cx.open_window(
            WindowOptions {
                titlebar: Some(TitlebarOptions {
                    title: Some("Harmony-NG Plugin Preview".into()),
                    ..Default::default()
                }),
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                window_min_size: Some(size(px(390.), px(460.))),
                ..Default::default()
            },
            move |window, cx| {
                cx.new(|cx| {
                    let mut view = PluginLibrary::new(cx);
                    window.focus(&view.focus_handle(cx), cx);
                    if mode.as_deref() == Some("--unavailable") {
                        return view;
                    }
                    let mut raw = inventory();
                    if mode.as_deref() == Some("--empty") {
                        raw["plugins"] = json!([]);
                    }
                    let mut records: Vec<Record> = serde_json::from_str(include_str!(
                        "../../core/tests/fixtures/plugin-measurements-v1.json"
                    ))
                    .unwrap();
                    let lamp_hash = "c".repeat(64);
                    let keys_hash = "d".repeat(64);
                    let ram64 = mode.as_deref() == Some("--64");
                    let total = if ram64 { 60416 } else { 30720 };
                    let system = json!({"ok":true,"mem_total_kb":total,"mem_available_kb":6656});
                    let build = if ram64 {
                        "f".repeat(64)
                    } else {
                        "e".repeat(64)
                    };
                    let mut now = 1_800_000_120;
                    match mode.as_deref() {
                        Some("--stale") => now += 91 * 86400,
                        Some("--missing") => records.clear(),
                        Some("--short") => {
                            raw["plugins"][0]["version"] = json!("0.9.0");
                            raw["plugins"][0]["manifest"]["version"] = json!("0.9.0");
                            raw["storage"]["free_bytes"] = json!(240 * 1024);
                        }
                        _ => {}
                    }
                    let targets = [
                        Target {
                            release: Release {
                                id: "desk-lamp",
                                version: "1.0.0",
                                sha256: &lamp_hash,
                            },
                            scenario: "lamp-local-v1",
                        },
                        Target {
                            release: Release {
                                id: "studio-keypad",
                                version: "2.1.0",
                                sha256: &keys_hash,
                            },
                            scenario: "studio-keys-v1",
                        },
                    ];
                    view.show_examples(
                        &Report {
                            hub: "Demo Hub",
                            access: Access::Administrator,
                            inventory: &raw,
                            system: Some(&system),
                            firmware_build: Some(&build),
                            supports_input: |m| m == &manifests()["remote"],
                            targets: &targets,
                            records: &records,
                            channel: Channel::Examples,
                            now,
                        },
                        catalog::CATALOG,
                        cx,
                    );

                    view
                })
            },
        )
        .detach_and_log_err(cx);
        cx.on_window_closed(|cx, _| cx.quit()).detach();
        cx.activate(true);
    });
}
