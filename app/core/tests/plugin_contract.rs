use hng_core::plugin_contract::{
    inspect, review, Access, Incompatible as Error, InventoryError, Role, State,
};
use serde_json::{json, Value};

fn fixture(role: &str) -> Value {
    let examples: Value =
        serde_json::from_str(include_str!("fixtures/plugin-manifests-v1.json")).unwrap();
    examples[role].clone()
}

fn row(manifest: Value) -> Value {
    json!({"id":manifest["id"], "version":manifest["version"], "manifest":manifest,
        "enabled":true, "running":true, "stopped":false, "compatible":true})
}

#[test]
fn roles_are_explicit_and_do_not_depend_on_plugin_names() {
    let mut device = fixture("device");
    device["name"] = json!("Studio Keypad");
    let mut remote = fixture("remote");
    remote["name"] = json!("Light");
    let raw = json!({"ok":true, "plugins":[row(device),row(remote.clone())]});
    let result = review(Access::Administrator, &raw, |m| m == &remote).unwrap();
    assert_eq!(result[0].support.unwrap().role, Role::Device);
    assert_eq!(result[1].support.unwrap().role, Role::Input);
    assert_eq!(result[1].state, State::Running);
    // A valid definition alone cannot register a transport or approve artwork.
    let mut replacement = raw.clone();
    replacement["plugins"][1]["manifest"]["remote_definition"]["mapper"]["image"] =
        json!("b".repeat(64));
    assert_eq!(
        review(Access::Administrator, &replacement, |m| m == &remote).unwrap()[1].support,
        Err(Error::InputProfile)
    );
}

#[test]
fn incompatible_installs_remain_visible_without_a_guessed_role() {
    let mut legacy = fixture("device");
    legacy.as_object_mut().unwrap().remove("plugin_api");
    let raw = json!({"ok":true,"plugins":[row(legacy),row(fixture("remote"))]});
    let rows = review(Access::Administrator, &raw, |_| false).unwrap();
    assert_eq!(rows[0].state, State::Running);
    assert_eq!(rows[0].support, Err(Error::MissingApi));
    assert!(Error::MissingApi.to_string().contains("API 1"));
    assert_eq!(rows[1].support, Err(Error::InputProfile));
    for bad in [
        json!(0),
        json!(2),
        json!("1"),
        json!(true),
        json!(null),
        json!(1.0),
    ] {
        let mut m = fixture("device");
        m["plugin_api"] = bad;
        assert_eq!(inspect(&m), Err(Error::UnsupportedApi));
    }
}

#[test]
fn reject_unknown_roles_extra_capabilities_and_permissions() {
    for (key, bad, why) in [
        ("kind", json!("bridge"), Error::UnknownRole),
        ("kind", json!(null), Error::UnknownRole),
        ("capabilities", json!(["input.buttons"]), Error::Capability),
        (
            "capabilities",
            json!(["device.commands", "future"]),
            Error::Capability,
        ),
        (
            "capabilities",
            json!(["device.commands", "device.commands"]),
            Error::Capability,
        ),
        ("capabilities", json!([]), Error::Capability),
        ("permissions", json!(["admin"]), Error::Permissions),
        ("permissions", json!(false), Error::Permissions),
        ("permissions", json!(null), Error::Permissions),
    ] {
        let mut m = fixture("device");
        m[key] = bad;
        assert_eq!(inspect(&m), Err(why));
    }
    for key in ["kind", "capabilities", "permissions"] {
        let mut m = fixture("remote");
        m.as_object_mut().unwrap().remove(key);
        assert!(inspect(&m).is_err());
    }
}

#[test]
fn device_and_input_definitions_are_mutually_exclusive() {
    for (key, bad) in [
        ("id", json!("wrong")),
        ("version", json!("")),
        ("entrypoint", json!("/bin/tool")),
        ("entrypoint", json!("bin/../tool")),
        ("remote_definition", json!({})),
        ("device_definition", json!({})),
    ] {
        let mut m = fixture("device");
        m[key] = bad;
        assert_eq!(inspect(&m), Err(Error::Definition));
    }
    for key in ["entrypoint", "files", "device_definition"] {
        let mut m = fixture("remote");
        m[key] = json!("unexpected");
        assert_eq!(inspect(&m), Err(Error::Definition));
    }
}

#[test]
fn input_keys_and_artwork_are_bounded_and_unambiguous() {
    let mut many = json!({});
    for i in 0..65 {
        many[format!("{i:02x}")] = json!(format!("key{i}"));
    }
    for (pointer, bad) in [
        ("/buttons", many),
        ("/buttons", json!({})),
        ("/buttons", json!({"ff":"cue","ab":"cue"})),
        ("/buttons", json!({"1":"cue"})),
        ("/buttons/01", json!("x".repeat(24))),
        ("/transport", json!("")),
        ("/mapper/version", json!(0)),
        ("/mapper/image", json!("A".repeat(64))),
        ("/mapper/image", json!("a".repeat(63))),
        ("/mapper/labels", json!({"missing":"No button"})),
        ("/mapper/labels/cue", json!("x".repeat(65))),
    ] {
        let mut m = fixture("remote");
        *m["remote_definition"].pointer_mut(pointer).unwrap() = bad;
        assert_eq!(inspect(&m), Err(Error::Definition), "{pointer}");
    }
}

#[test]
fn live_review_requires_current_admin_access_and_real_success() {
    let mut raw = json!({"ok":true,"plugins":[row(fixture("remote"))]});
    for access in [Access::Unknown, Access::Restricted] {
        assert_eq!(
            review(access, &raw, |_| panic!("no host lookup")),
            Err(InventoryError::Access)
        );
    }
    raw["ok"] = json!("true");
    assert_eq!(
        review(Access::Administrator, &raw, |_| panic!("no host lookup")),
        Err(InventoryError::Unavailable)
    );
    let empty = json!({"ok":true,"plugins":[]});
    assert!(review(Access::Administrator, &empty, |_| false)
        .unwrap()
        .is_empty());
}

#[test]
fn role_cannot_override_inventory_identity_or_platform() {
    let r = row(fixture("device"));
    let mut raw = json!({"ok":true,"plugins":[r,r]});
    assert_eq!(
        review(Access::Administrator, &raw, |_| false),
        Err(InventoryError::Identity)
    );
    raw["plugins"] = json!([r]);
    for (key, bad, why) in [
        ("id", json!("other-unit"), Error::Identity),
        ("version", json!("9.0"), Error::Identity),
        ("compatible", json!(false), Error::Platform),
        ("compatible", json!(null), Error::Platform),
    ] {
        let mut v = raw.clone();
        v["plugins"][0][key] = bad;
        assert_eq!(
            review(Access::Administrator, &v, |_| false).unwrap()[0].support,
            Err(why)
        );
    }
    raw["plugins"][0]["id"] = json!("");
    assert_eq!(
        review(Access::Administrator, &raw, |_| false),
        Err(InventoryError::Identity)
    );
}

#[test]
fn stopped_disabled_and_contradictory_states_stay_distinct() {
    let mut raw = json!({"ok":true,"plugins":[row(fixture("device"))]});
    for (enabled, running, stopped, state) in [
        (true, false, false, State::Inactive),
        (true, false, true, State::Stopped),
        (false, false, false, State::Disabled),
        (false, true, false, State::Unknown),
        (true, true, true, State::Unknown),
    ] {
        raw["plugins"][0]["enabled"] = json!(enabled);
        raw["plugins"][0]["running"] = json!(running);
        raw["plugins"][0]["stopped"] = json!(stopped);
        assert_eq!(
            review(Access::Administrator, &raw, |_| false).unwrap()[0].state,
            state
        );
    }
}
