//! Pure, offline adapter to the desktop editor. No transport or Hub credentials.
#![allow(dead_code)]
extern crate self as hng_core;
pub mod hub {
    pub use hng_remotes as remotes;
    pub mod account {
        pub mod ram {
            include!("../../hub-account/src/ram/capacity.rs");
        }
    }
}
mod catalog;
mod input_art {
    include!(concat!(env!("OUT_DIR"), "/input_art.rs"));
}
#[cfg(test)]
#[path = "../../desktop/src/demo_home.rs"]
mod demo_home;
#[path = "../../desktop/src/companion/mapper.rs"]
mod mapper;
#[path = "../../desktop/src/companion/model.rs"]
mod model;
pub mod photos;
mod map_error {
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub enum Error {
        Validation(&'static str),
        Rejected,
    }
    pub type Result<T> = std::result::Result<T, Error>;
    impl Error {
        pub fn message(self) -> String {
            match self {
                Self::Validation(m) => m.into(),
                Self::Rejected => "Administrator required.".into(),
            }
        }
    }
}
use model::Hub;
use serde_json::{json, Value};
pub use mapper::matter::{matter_device, targets};

use base64::{engine::general_purpose::STANDARD, Engine};
use hng_remotes::{Kind, Remotes};
use mapper::{Action, Draft, Scope, Source};
use sha2::{Digest, Sha256};
const BAD: &str =
    "The Hub or remote is unavailable. Check administrator access and reopen the editor.";
const INVALID: &str =
    "This assignment is unavailable. Check the device, activity and input plugin.";
fn scope(key: &str, h: &Hub, d: &Draft) -> Result<Scope, String> {
    if key.is_empty() {
        return Ok(Scope::Default);
    }
    if let Some(id) = key.strip_prefix("a:").filter(|id| h.activity(id).is_some()) {
        return Ok(Scope::Activity(id.into()));
    }
    if let Some(id) = key
        .strip_prefix("d:")
        .filter(|id| d.remote.touchscreen.is_some() && h.device(id).is_some())
    {
        return Ok(Scope::Device(id.into()));
    }
    Err(INVALID.into())
}
fn describe(d: &Draft, h: &Hub, k: &str) -> String {
    let (b, prefix) = if d.binding(k).is_object() {
        (d.binding(k), "")
    } else if let Some(b) = d.inherited(k).filter(|b| b.is_object()) {
        (b, "Inherited · ")
    } else {
        return "Unassigned".into();
    };
    let title = match b["action"].as_str().or(b["type"].as_str()) {
        Some("activity_start") => format!(
            "Start {}",
            model::id(&b["activityId"])
                .and_then(|id| h.activity(&id))
                .map_or("unknown activity", |a| &a.name)
        ),
        Some("activity_stop") => "Stop current activity".into(),
        _ => {
            let name = b["command"].as_str().unwrap_or("Existing command");
            let id = model::id(&b["deviceId"]).unwrap_or_default();
            if let Some((label, _)) = targets(h)
                .into_iter()
                .find(|(_, c)| c.device == id && c.name == name)
            {
                format!("Matter · {label}")
            } else {
                format!("{} · {name}", h.device(&id).map_or("Device", |d| &d.name))
            }
        }
    };
    format!("{prefix}{title}")
}
fn render(v: &Value) -> Result<Value, String> {
    let s = &v["snapshot"];
    let slot = s["slot"].as_u64().filter(|n| *n <= 6).ok_or(BAD)? as u8;
    let status = &s["status"];
    let unit = Source::unit_id(status).ok_or(BAD)?;
    let h = Hub::from_json(
        status.clone(),
        s["activities"].clone(),
        s["devices"].clone(),
        json!({"state":0,"activity":"-1"}),
    )
    .filter(|h| h.admin)
    .ok_or(BAD)?;
    let mut list = Remotes::default();
    let kind = if slot == 0 {
        list.apply_bt_status(&s["remote"]);
        Kind::Ps3
    } else {
        list.apply_rf_status(&s["remote"]);
        Kind::Rf { slot }
    };
    let remote = list
        .list()
        .into_iter()
        .find(|r| r.kind == kind)
        .ok_or(BAD)?
        .clone();
    let mut source = Source::read(&remote, &s["remote"]).map_err(|e| e.message())?;
    source.installed(&s["plugins"]).map_err(|e| e.message())?;
    let identity = source.identity.clone();
    if identity.is_empty() || identity == "00:00:00:00:00:00" {
        return Err(BAD.into());
    }
    let plugins = Source::plugin_state(&s["plugins"]).map_err(|e| e.message())?;
    let fingerprint = json!([
        unit,
        slot,
        identity,
        remote.id,
        remote.model.name(),
        source.scoped,
        plugins.fingerprint,
        s["activities"],
        s["devices"],
        s["map"]
    ]);
    let guard = format!("{:x}", Sha256::digest(fingerprint.to_string()));
    let photo = photos::Photo::for_model(remote.model).ok_or(INVALID)?;
    let mut d = Draft::open(remote, source, s["map"].clone(), &h).map_err(|e| e.message())?;
    d.plugins = plugins;
    let active = d.plugins.matter_ready;
    let matter = targets(&h);
    let mut changes = vec![];
    for op in v["ops"].as_array().ok_or(INVALID)? {
        d.scope = scope(op["scope"].as_str().ok_or(INVALID)?, &h, &d)?;
        d.selected = op["key"].as_str().ok_or(INVALID)?.into();
        let action = match op["action"].as_str() {
            Some("start") => Action::Start(op["id"].as_str().ok_or(INVALID)?.into()),
            Some("stop") => Action::Stop,
            Some("clear") => Action::Clear,
            Some(a @ ("bind" | "toggle")) => {
                let dev = h.device(op["id"].as_str().ok_or(INVALID)?).ok_or(INVALID)?;
                let cmd = dev
                    .commands
                    .get(op["index"].as_u64().ok_or(INVALID)? as usize)
                    .ok_or(INVALID)?;
                if matter_device(&dev.raw) && (!active || !matter.iter().any(|(_, c)| c == cmd)) {
                    return Err(INVALID.into());
                }
                if a == "bind" {
                    Action::Bind(cmd.clone())
                } else {
                    Action::Toggle(cmd.clone())
                }
            }
            _ => return Err(INVALID.into()),
        };
        d.edit(&h, action).map_err(|e| e.message())?;
        let context = match &d.scope {
            Scope::Default => "Default",
            Scope::Activity(id) => &h.activity(id).unwrap().name,
            Scope::Device(id) => &h.device(id).unwrap().name,
        };
        let change = if op["action"] == "toggle" {
            let dev = h.device(op["id"].as_str().unwrap()).unwrap();
            let c = &dev.commands[op["index"].as_u64().unwrap() as usize];
            format!(
                "{} · {} → {}",
                context,
                c.name,
                if d.visible(dev, c) {
                    "On screen"
                } else {
                    "Hidden"
                }
            )
        } else {
            format!(
                "{} · {} → {}",
                context,
                d.selected,
                describe(&d, &h, &d.selected)
            )
        };
        changes.push(change);
    }
    d.scope = scope(v["scope"].as_str().unwrap_or(""), &h, &d)?;
    let mut spots = vec![];
    for &(key, x, y) in photo.keys {
        if !d.allows(key) {
            continue;
        }
        let custom = d
            .source
            .profile
            .as_ref()
            .and_then(|p| p.buttons.get(key))
            .filter(|v| *v != key)
            .map(String::as_str);
        let name = custom
            .or_else(|| d.remote.model.companion_home_label(key))
            .unwrap_or(match key {
                "home" => "PS",
                "select" => "Enter",
                "back" => "Circle",
                "selectbutton" => "Select",
                _ => key,
            });
        spots.push(json!({"id":key,"name":name,"x":x,"y":y,"bound":d.binding(key).is_object(),"summary":describe(&d,&h,key)}));
    }
    if spots.is_empty() || slot == 0 && spots.len() != 51 {
        return Err(INVALID.into());
    }
    let mut options = vec![];
    let mut screens = vec![];
    for dev in &h.devices {
        if d.remote.touchscreen.is_some() && !matter_device(&dev.raw) {
            screens.push(json!({"id":dev.id,"name":dev.name}))
        }
        let browsing = matches!(&d.scope, Scope::Device(_));
        if matches!(&d.scope,Scope::Device(id) if id!=&dev.id) {
            continue;
        }
        for (i, c) in dev.commands.iter().enumerate() {
            let is_matter = matter_device(&dev.raw);
            let label = if is_matter {
                if !active {
                    continue;
                }
                let Some((label, _)) = matter.iter().find(|(_, cmd)| cmd == c) else {
                    continue;
                };
                label.clone()
            } else {
                c.name.clone()
            };
            options.push(json!({"id":dev.id,"device":dev.name,"index":i,"name":label,"matter":is_matter,"enabled":d.can_map(dev,c),
                "hard":browsing.then(||d.hard_key(dev,c)).flatten(),"visible":browsing&&d.visible(dev,c)}));
        }
    }
    let acts: Vec<_> = h
        .activities
        .iter()
        .map(|a| json!({"id":a.id,"name":a.name}))
        .collect();
    let mut result = json!({"guard":guard,"name":d.remote.name,"legacy":d.legacy(),"dirty":d.dirty(),"map":d.map.to_string(),"changes":changes,
        "buttons":spots,"commands":options,"activities":acts,"screens":screens,"width":photo.width,"height":photo.height});
    if v["image"] == true {
        macro_rules! picture {($($file:literal),*)=>{match photo.path{$(concat!("products/",$file)=>include_bytes!(concat!("../../gpui-ios/assets/products/",$file)).as_slice(),)* _=>return Err(INVALID.into())}}}
        let bytes = picture!(
            "ps3-bd.png",
            "harmony-elite.png",
            "harmony-950.png",
            "harmony-ultimate.png",
            "harmony-ultimate-home.png",
            "harmony-touch.png",
            "harmony-companion.png",
            "harmony-smart-control.png"
        );
        if slot == 0 && format!("{:x}", Sha256::digest(bytes)) != input_art::HASH {
            return Err(INVALID.into());
        }
        result["image"] = json!(STANDARD.encode(bytes));
    }
    Ok(result)
}

/// Apple callers pass a NUL-terminated JSON document and free the returned string with free().
/// # Safety
/// The input must remain readable until this synchronous call returns.
#[no_mangle]
pub unsafe extern "C" fn hng_render_map(input: *const libc::c_char) -> *mut libc::c_char {
    if input.is_null() {
        return std::ptr::null_mut();
    }
    let answer = std::panic::catch_unwind(|| {
        let request: Value = serde_json::from_slice(std::ffi::CStr::from_ptr(input).to_bytes())
            .map_err(|_| INVALID.to_string())?;
        if let Some(input) = request.get("catalog") {
            return catalog::catalog(input);
        }
        render(&request)
    })
    .unwrap_or_else(|_| Err(INVALID.into()))
    .unwrap_or_else(|error| json!({"error":error}));
    let Ok(text) = std::ffi::CString::new(answer.to_string()) else {
        return std::ptr::null_mut();
    };
    // Swift releases this buffer with free(). Use the C allocator directly
    // so MSVC builds don't depend on the non-standard strdup symbol.
    let bytes = text.as_bytes_with_nul();
    let output = libc::malloc(bytes.len()).cast::<u8>();
    if !output.is_null() {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), output, bytes.len());
    }
    output.cast()
}

/// # Safety
/// The caller supplies a readable, NUL-terminated RF status response.
#[no_mangle]
pub unsafe extern "C" fn hng_radio_slot(input: *const libc::c_char) -> i32 {
    if input.is_null() {
        return 0;
    }
    serde_json::from_slice(std::ffi::CStr::from_ptr(input).to_bytes())
        .ok()
        .and_then(|v| hng_remotes::radio::available_slot(&v).ok())
        .unwrap_or(0) as i32
}

pub use mapper::supported;

#[cfg(test)]
mod apple {
    use super::*;
    fn fixture() -> Value {
        let s: Value = serde_json::from_str(include_str!("../fixture.json")).unwrap();
        let plugin: Value =
            serde_json::from_str(include_str!("../../../plugins/ps3-bd-remote/manifest.json"))
                .unwrap();
        let mut v = json!({"snapshot":s,"ops":[],"scope":"","image":false});
        v["snapshot"]["plugins"]["plugins"]
            .as_array_mut()
            .unwrap()
            .push(json!({"id":"ps3-bd-remote","manifest":plugin,"running":true,"enabled":true}));
        v
    }
    #[test]
    fn c_editor_returns_a_c_owned_map() {
        let request = std::ffi::CString::new(fixture().to_string()).unwrap();
        unsafe {
            assert!(hng_render_map(std::ptr::null()).is_null());
            let output = hng_render_map(request.as_ptr());
            assert!(!output.is_null());
            let value =
                serde_json::from_slice::<Value>(std::ffi::CStr::from_ptr(output).to_bytes());
            libc::free(output.cast());
            assert_eq!(value.unwrap()["buttons"].as_array().unwrap().len(), 51);
        }
    }
    #[test]
    fn companion_hotspots() {
        let p = photos::Photo::for_model(hng_remotes::Model::Companion).unwrap();
        for key in [
            ("Ha1", 42, 113),
            ("Ha2", 42, 134),
            ("Ha3", 118, 113),
            ("Ha4", 118, 134),
            ("RockerUp", 80, 113),
            ("RockerDown", 80, 134),
        ] {
            assert!(p.keys.contains(&key));
        }
    }
    #[test]
    fn all_buttons_map_without_a_console() {
        let mut v = fixture();
        let out = render(&v).unwrap();
        let buttons = out["buttons"].as_array().unwrap();
        assert_eq!(buttons.len(), 51);
        assert_eq!(out["screens"], json!([]));
        for b in buttons {
            v["ops"] = json!([{"action":"stop","scope":"","key":b["id"]}]);
            let map: Value =
                serde_json::from_str(render(&v).unwrap()["map"].as_str().unwrap()).unwrap();
            assert_eq!(
                map["activities"]["-1"][format!("ps3:{}", b["id"].as_str().unwrap())]["action"],
                "activity_stop"
            );
        }
    }
    #[test]
    fn builtin_without_plugin_service() {
        let mut v = fixture();
        v["snapshot"]["plugins"] = json!({"plugins":[],"unsupported":true});
        assert_eq!(render(&v).unwrap()["buttons"].as_array().unwrap().len(), 51);
    }
    #[test]
    fn artwork_legacy_and_plugin_failures() {
        let mut v = fixture();
        let path = "/snapshot/plugins/plugins/1/manifest/remote_definition/mapper";
        *v.pointer_mut(path).unwrap() = json!({"version":1,"image":"b".repeat(64)});
        assert!(render(&v).is_err());
        v["snapshot"]["plugins"]["plugins"][1]["manifest"]["remote_definition"]
            .as_object_mut()
            .unwrap()
            .remove("mapper");
        assert!(render(&v).is_err());
        v["snapshot"]["plugins"]["plugins"][1]["manifest"]["version"] = json!("1.0.0");
        assert!(render(&v).is_ok());
        v["snapshot"]["plugins"]["plugins"][1]["enabled"] = json!(false);
        assert!(render(&v).is_err());
    }
    #[test]
    fn matter_override_reopen_and_reset() {
        let mut v = fixture();
        v["scope"] = json!("a:1");
        v["ops"] = json!([{"scope":"a:1","key":"red","action":"bind","id":"smart","index":3}]);
        let out = render(&v).unwrap();
        let summary = |out: &Value| {
            out["buttons"]
                .as_array()
                .unwrap()
                .iter()
                .find(|b| b["id"] == "red")
                .unwrap()["summary"]
                .as_str()
                .unwrap()
                .to_string()
        };
        assert!(summary(&out).contains("Movie lights"));
        v["snapshot"]["plugins"]["plugins"][0]["running"] = json!(false);
        assert!(render(&v).is_err());
        v["snapshot"]["plugins"]["plugins"][0]["running"] = json!(true);
        v["snapshot"]["map"] = serde_json::from_str(out["map"].as_str().unwrap()).unwrap();
        v["ops"] = json!([]);
        assert_eq!(summary(&render(&v).unwrap()), summary(&out));
        v["ops"] = json!([{"scope":"a:1","key":"red","action":"clear"}]);
        assert!(summary(&render(&v).unwrap()).contains("Inherited · Matter · Button 1"));
    }
}
