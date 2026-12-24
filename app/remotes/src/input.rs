//! Declarative input profiles. A plugin describes its controls and setup;
//! it never picks a write endpoint, a map namespace or a device action.
use serde_json::Value;
use std::collections::BTreeMap;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Profile {
    pub id: String,
    pub transport: String,
    /// SHA-256 lookup in the host's offline artwork registry. Never a path or URL.
    pub image: Option<String>,
    pub buttons: BTreeMap<String, String>,
    pub steps: Vec<String>,
    /// Where each button sits on that photo. Plugins from before this field have none.
    pub layout: Option<Layout>,
    /// Default ordered Harmony command candidates per button name, so adding an input
    /// remote can auto-populate common controls (d-pad, enter, back, playback, etc.).
    pub default_bindings: BTreeMap<String, Vec<String>>,
}

/// Button centres, from the top left of a `width` × `height` canvas.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Layout {
    pub width: u16,
    pub height: u16,
    pub spots: BTreeMap<String, (u16, u16)>,
}

impl Layout {
    /// None unless it places every button once, inside the canvas.
    fn parse(v: &Value, buttons: &BTreeMap<String, String>) -> Option<Self> {
        let size = |v: &Value| {
            v.as_u64()
                .filter(|n| (1..=4096).contains(n))
                .map(|n| n as u16)
        };
        let (width, height) = (size(&v["width"])?, size(&v["height"])?);
        let raw = v["hotspots"].as_object()?;
        let mut seen = std::collections::BTreeSet::new();
        let mut spots = BTreeMap::new();
        for (name, at) in raw {
            let at = at.as_array().filter(|a| a.len() == 2)?;
            let (x, y) = (size(&at[0])?, size(&at[1])?);
            if !buttons.contains_key(name) || x >= width || y >= height || !seen.insert((x, y)) {
                return None;
            }
            spots.insert(name.clone(), (x, y));
        }
        (spots.len() == buttons.len()).then_some(Self {
            width,
            height,
            spots,
        })
    }
}

/// A made-up PS3 remote plugin for the demo and tests, with the key names of the shared drawing.
pub fn sample_ps3() -> Value {
    let buttons: serde_json::Map<_, _> = crate::design::ps3()
        .keys
        .iter()
        .enumerate()
        .map(|(i, k)| (format!("{i:02x}"), k.names[0].into()))
        .collect();
    serde_json::json!({"id":"ps3-bd-remote","kind":"remote","version":"1.1.0","name":"PS3 Blu-ray remote",
        "description":"Use a Sony PS3 Blu-ray remote to control Harmony activities over Bluetooth.",
        "remote_definition":{"transport":"bluetooth-bd-v1","buttons":buttons,
            "pairing_hint":"Hold START + ENTER until the light blinks.",
            "mapper":{"version":1,"image":"0".repeat(64),"labels":{"home":"PS","select":"Enter"}}}})
}

fn plain(v: &Value, max: usize) -> Option<&str> {
    v.as_str()
        .filter(|s| !s.trim().is_empty() && s.len() <= max && !s.contains(char::is_control))
}

fn ident(v: &Value, max: usize) -> Option<&str> {
    plain(v, max).filter(|s| {
        s.bytes()
            .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || matches!(c, b'_' | b'-'))
    })
}

impl Profile {
    pub fn parse(manifest: &Value) -> Option<Self> {
        if manifest["kind"] != "remote" || manifest.get("device_definition").is_some() {
            return None;
        }
        let id = ident(&manifest["id"], 64)?.to_owned();
        let def = &manifest["remote_definition"];
        let transport = ident(&def["transport"], 64)?.to_owned();
        let map = &def["mapper"];
        if def.get("mapper").is_some() && map["version"] != 1 {
            return None;
        }
        let image = match map.get("image") {
            Some(v) => {
                let hash = plain(v, 64)?;
                if hash.len() != 64
                    || !hash
                        .bytes()
                        .all(|c| c.is_ascii_digit() || matches!(c, b'a'..=b'f'))
                {
                    return None;
                }
                Some(hash.to_owned())
            }
            None if id == "ps3-bd-remote" && manifest["version"] == "1.0.0" => None,
            None => return None,
        };
        let mut buttons = BTreeMap::new();
        let raw = def["buttons"].as_object()?;
        if !(1..=64).contains(&raw.len()) {
            return None;
        }
        for v in raw.values() {
            let name = ident(v, 23)?;
            if buttons.insert(name.into(), name.into()).is_some() {
                return None;
            }
        }
        if let Some(labels) = map.get("labels") {
            for (name, label) in labels.as_object()? {
                *buttons.get_mut(name)? = plain(label, 64)?.into();
            }
        }
        let mut steps = Vec::new();
        if let Some(items) = map.get("setup_steps") {
            let rows = items.as_array()?;
            if rows.len() > 6 {
                return None;
            }
            for row in rows {
                steps.push(plain(row, 180)?.into())
            }
        } else if let Some(hint) = def.get("pairing_hint") {
            steps.push(plain(hint, 180)?.into());
        }
        let layout = Layout::parse(&map["layout"], &buttons);
        let mut default_bindings = BTreeMap::new();
        if let Some(raw_defaults) = def.get("default_bindings") {
            for (name, candidates) in raw_defaults.as_object()? {
                if !buttons.contains_key(name) {
                    return None;
                }
                let list = candidates.as_array()?;
                if list.is_empty() || list.len() > 8 {
                    return None;
                }
                let mut parsed = Vec::with_capacity(list.len());
                for item in list {
                    parsed.push(plain(item, 48)?.into());
                }
                default_bindings.insert(name.clone(), parsed);
            }
        }
        Some(Self {
            id,
            transport,
            image,
            buttons,
            steps,
            layout,
            default_bindings,
        })
    }

    /// Returns the first command in `commands` matching any preferred default candidate
    /// for `button` (case-insensitive).
    pub fn default_command_for<'a, S: AsRef<str>>(
        &self,
        button: &str,
        commands: &'a [S],
    ) -> Option<&'a str> {
        let prefs = self.default_bindings.get(button)?;
        for pref in prefs {
            if let Some(found) = commands
                .iter()
                .find(|c| c.as_ref().eq_ignore_ascii_case(pref))
            {
                return Some(found.as_ref());
            }
        }
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    #[test]
    fn the_published_ps3_layout_places_every_button() {
        let m = include_str!("../tests/fixtures/ps3-bd-remote.json");
        let profile = Profile::parse(&serde_json::from_str(m).unwrap()).unwrap();
        let layout = profile.layout.as_ref().unwrap();
        assert_eq!((layout.width, layout.height), (170, 690));
        assert_eq!((profile.buttons.len(), layout.spots.len()), (51, 51));
        assert_eq!(
            profile.default_command_for("up", &["PowerToggle", "DirectionUp"]),
            Some("DirectionUp")
        );
        assert_eq!(
            profile.default_command_for("select", &["Enter", "Menu"]),
            Some("Enter")
        );
        assert_eq!(
            profile.default_command_for("play", &["PlayPause"]),
            Some("PlayPause")
        );
        assert_eq!(profile.default_command_for("up", &["VolumeUp"]), None);
    }

    #[test]
    fn default_bindings_reject_unknown_buttons_and_empty_lists() {
        let mut m = sample_ps3();
        m["remote_definition"]["default_bindings"] = json!({"nonexistent": ["DirectionUp"]});
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["default_bindings"] = json!({"up": []});
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["default_bindings"] = json!({"up": ["DirectionUp", "Up"]});
        let p = Profile::parse(&m).unwrap();
        assert_eq!(p.default_command_for("up", &["Up"]), Some("Up"));
    }

    #[test]
    fn a_layout_must_place_every_button_once_inside_the_photo() {
        let mut m = sample_ps3();
        assert_eq!(Profile::parse(&m).unwrap().layout, None);
        let names: Vec<_> = Profile::parse(&m).unwrap().buttons.into_keys().collect();
        let spots: serde_json::Map<_, _> = names
            .iter()
            .enumerate()
            .map(|(i, n)| (n.clone(), json!([5 + i, 9])))
            .collect();
        m["remote_definition"]["mapper"]["layout"] =
            json!({"width":170,"height":690,"hotspots":spots});
        let layout = Profile::parse(&m).unwrap().layout.unwrap();
        assert_eq!((layout.width, layout.spots.len()), (170, 51));
        for bad in [
            json!([5, 9]),
            json!([170, 9]),
            json!([0, 9]),
            json!([1.5, 9]),
            json!([9]),
        ] {
            let mut m = m.clone();
            m["remote_definition"]["mapper"]["layout"]["hotspots"][&names[1]] = bad;
            // The plugin still works. Only its layout is ignored.
            assert_eq!(Profile::parse(&m).unwrap().layout, None);
        }
        m["remote_definition"]["mapper"]["layout"]["hotspots"]
            .as_object_mut()
            .unwrap()
            .remove(&names[1]);
        assert_eq!(Profile::parse(&m).unwrap().layout, None);
    }
    #[test]
    fn a_second_input_can_supply_setup_and_button_names_without_a_new_ui() {
        let mut m = json!({"id":"test-pad","kind":"remote","remote_definition":{
          "transport":"example-v1","buttons":{"01":"go","02":"next"},
          "mapper":{"version":1,"labels":{"go":"Start music"},"setup_steps":["Wake the pad.","Choose a button."]}}});
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["mapper"]["image"] = json!("https://example.invalid/icon.png");
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["mapper"]["image"] = json!("a".repeat(64));
        let p = Profile::parse(&m).unwrap();
        assert_eq!(p.buttons["go"], "Start music");
        assert_eq!(p.steps.len(), 2);
        m["kind"] = json!("device");
        assert!(Profile::parse(&m).is_none());
        m["kind"] = json!("remote");
        m["remote_definition"]["mapper"]["labels"]["unknown"] = json!("Phantom");
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["mapper"] = json!({"version":2});
        assert!(Profile::parse(&m).is_none());
        m["remote_definition"]["mapper"] = json!({"version":1,"setup_steps":["x".repeat(181)]});
        assert!(Profile::parse(&m).is_none());
    }

    /// The plugin's manifest, under both names of its transport.
    #[test]
    fn real_manifests_parse_alike() {
        let read = |file: &str| {
            let path = format!("{}/tests/fixtures/{file}", env!("CARGO_MANIFEST_DIR"));
            let text = std::fs::read_to_string(path).unwrap();
            Profile::parse(&serde_json::from_str(&text).unwrap()).unwrap()
        };
        let (new, old) = (read("ps3-bd-remote.json"), read("ps3-bd-remote-bd-v1.json"));
        assert_eq!(new.transport, "classic-hid-input-v1");
        assert_eq!(old.transport, "bluetooth-bd-v1");
        assert_eq!(new.buttons, old.buttons);
        assert!(!new.default_bindings.is_empty() && !old.default_bindings.is_empty());
        for key in &crate::design::ps3().keys {
            assert!(new.buttons.contains_key(key.names[0]), "{}", key.names[0]);
        }
    }
}
