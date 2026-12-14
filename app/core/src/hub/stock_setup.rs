//! The Logitech setup of a stock Hub (`/data/resources`) brought into Harmony-NG: its devices,
//! activities and remote maps, as `config/devices.json`, `config/activities.json`,
//! `config/settings.json` and `remote_slot<N>_map.json`.
//!
//! Port of the stock import of `tools/migrate_hub_configs.py` (`migrate_directory` on a stock
//! `resources` folder, the path `build/deploy_hub.py` takes), rule for rule: a test runs it on
//! every stock setup the Python tool's own tests import and on synthetic ones, and compares the
//! files and the warnings with what the Python tool made of them
//! (`tests/fixtures/stock_setup_cases.py`).
//!
//! The stock files are JSON written by the Hub's firmware. The Python tool reads them with
//! Python's loose typing (`a or b`, `str(x)`, `int(x)` that falls back to a default), and so does
//! this port, with the same results, including where its rules are odd. Two differences: an
//! entry of the wrong kind deep in a file (a number where an object is expected) is read as
//! empty here, where the Python tool stops with an error; a file whose top level is not an object
//! stops both. Not ported, as the deploy never takes them: the import of a Harmony-NG or codex
//! config folder, of a backup bundle and of a `.tar.gz`.

use std::collections::{BTreeMap, HashMap};

use serde_json::{json, Map, Value};

/// The Hub's RF remote slots (`payload/source/remote_slots.h` `REMOTE_SLOT_MAX`).
pub const REMOTE_SLOT_MAX: usize = 6;
const TRANSPORT_IR: i64 = 1;
/// Sony's BD Remote over Bluetooth: the PS3.
const TRANSPORT_PLAYSTATION: i64 = 8;
const TRANSPORT_BT: i64 = 32;

/// The BD Remote key codes the Hub sends to a host paired with the PS3 profile
/// (payload/source/hub_btstack/bt_ps3.c).
const PS3_KEY_CODES: [u8; 56] = [
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x0C, 0x0E, 0x0F, 0x10, 0x11,
    0x16, 0x1A, 0x28, 0x30, 0x31, 0x32, 0x33, 0x34, 0x38, 0x39, 0x40, 0x43, 0x50, 0x51, 0x52, 0x53,
    0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x63, 0x64,
    0x65, 0x70, 0x75, 0x76, 0x80, 0x81, 0x82, 0x83,
];
const DEFAULT_INPUT_STEP_DELAY_MS: i64 = 300;
const PRESS_MIN_REPEATS_MAX: i64 = 20;
const STOCK_NUMPAD_GROUP: i64 = 2;
const STOCK_GESTURE_REMOVED: i64 = 4;
const SCREEN_BUTTONS_PER_REMOTE: usize = 240;

/// Button names `hub_rf`'s `map_button_code()` produces (`rf_keymap.c`).
const HUB_BUTTON_NAMES: [&str; 51] = [
    "Back",
    "Blue",
    "ChannelDown",
    "ChannelUp",
    "DirectionDown",
    "DirectionLeft",
    "DirectionRight",
    "DirectionUp",
    "DownArrow",
    "Dvr",
    "Exit",
    "FastForward",
    "Green",
    "Guide",
    "Ha1",
    "Ha2",
    "Ha3",
    "Ha4",
    "Info",
    "Live",
    "Menu",
    "MovieActivity",
    "MusicActivity",
    "Number0",
    "Number1",
    "Number2",
    "Number3",
    "Number4",
    "Number5",
    "Number6",
    "Number7",
    "Number8",
    "Number9",
    "NumberEnter",
    "NumberPlus",
    "Pause",
    "Play",
    "PowerOffActivity",
    "Record",
    "Red",
    "Rewind",
    "RockerDown",
    "RockerUp",
    "Select",
    "Stop",
    "UpArrow",
    "VolumeDown",
    "VolumeMute",
    "VolumeUp",
    "WatchTVActivity",
    "Yellow",
];

/// The stock touchscreen remote's gesture pad keys.
const STOCK_GESTURE_KEYS: [&str; 5] = ["SwipeUp", "SwipeDown", "SwipeLeft", "SwipeRight", "Tap"];

/// Stock activity roles, in the order that picks the device controlling an activity.
const MAIN_ROLE_TYPES: [&str; 6] = [
    "PlayGameActivityRole",
    "PlayMovieActivityRole",
    "PlayMusicActivityRole",
    "SmartTVActivityRole",
    "ChannelChangingActivityRole",
    "DisplayActivityRole",
];

const VOLUME_BUTTONS: [&str; 3] = ["VolumeUp", "VolumeDown", "VolumeMute"];

/// The stock files of a Hub, as text.
#[derive(Debug, Clone, Default)]
pub struct StockFiles {
    pub device_list: String,
    pub activity_list: Option<String>,
    pub map_list: Option<String>,
}

/// The setup in Harmony-NG's files.
#[derive(Debug, Clone)]
pub struct Converted {
    /// Each file, by its path under `/data/harmony`.
    pub files: Vec<(String, Value)>,
    pub devices: usize,
    pub activities: usize,
    /// What could not be brought in as it was.
    pub warnings: Vec<String>,
}

/// A stock file that cannot be read: the Python tool stops on it too.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
#[error("{file} cannot be read: {reason}")]
pub struct ConvertError {
    pub file: String,
    pub reason: String,
}

/// Converts the stock setup, as `migrate_hub_configs.py --src <resources>` does.
pub fn convert(files: &StockFiles) -> Result<Converted, ConvertError> {
    let parse = |file: &str, text: &str| -> Result<Value, ConvertError> {
        let value: Value = serde_json::from_str(text).map_err(|e| ConvertError {
            file: file.to_owned(),
            reason: e.to_string(),
        })?;
        if value.is_object() {
            Ok(value)
        } else {
            Err(ConvertError {
                file: file.to_owned(),
                reason: "it is not a JSON object".to_owned(),
            })
        }
    };
    let device_list = parse("DeviceList.json", &files.device_list)?;
    let activity_list = files
        .activity_list
        .as_deref()
        .map(|t| parse("ActivityList.json", t))
        .transpose()?;
    let map_list = files
        .map_list
        .as_deref()
        .map(|t| parse("MapList.json", t))
        .transpose()?;

    let mut warnings = Vec::new();
    let mut devices = stock_devices(&device_list, &mut warnings);
    let (mut activities, id_map) = match &activity_list {
        Some(list) => {
            let (acts, ids) = stock_activities(list, &device_list, &mut warnings);
            (Some(acts), ids)
        }
        None => {
            warnings.push(
                "ActivityList.json not found next to DeviceList.json: no activities migrated"
                    .to_owned(),
            );
            (None, HashMap::new())
        }
    };

    let dev_map = shorten_device_ids(&mut devices, activities.as_mut());
    check_step_commands(&devices, activities.as_deref(), &mut warnings);

    let mut roles: HashMap<String, HashMap<String, String>> = HashMap::new();
    let mut stock_maps = Vec::new();
    if let (Some(list), Some(_)) = (&activity_list, &activities) {
        roles = stock_activity_roles(list, &id_map)
            .into_iter()
            .map(|(aid, r)| {
                let r = r
                    .into_iter()
                    .map(|(rt, did)| {
                        let did = dev_map.get(&did).cloned().unwrap_or(did);
                        (rt, did)
                    })
                    .collect();
                (aid, r)
            })
            .collect();
        if let Some(maps) = &map_list {
            let devices_obj = json!({ "devices": devices });
            let all = stock_remote_maps(maps, &devices_obj, &dev_map, &id_map, &mut warnings);
            stock_maps = fit_remote_maps(all, &mut warnings);
        }
    }

    let mut out = Vec::new();
    let device_count = devices.len();
    let devices_obj = json!({ "devices": devices });
    let activity_count = activities.as_ref().map_or(0, Vec::len);
    let activities_obj = activities.map(|a| json!({ "activities": a }));
    out.push(("config/devices.json".to_owned(), devices_obj.clone()));
    if let Some(acts) = &activities_obj {
        out.push(("config/activities.json".to_owned(), acts.clone()));
    }
    out.push((
        "config/settings.json".to_owned(),
        json!({
            "hub_name": "Harmony Hub",
            "dry_run": 0,
            "bt_auto_reconnect": 1,
            "bt_reconnect_duration_sec": 0,
            "bt_reconnect_delay_sec": -1
        }),
    ));
    let mut stock_maps = stock_maps.into_iter();
    for slot in 1..=REMOTE_SLOT_MAX {
        let product = if slot == 1 {
            "Harmony Remote"
        } else {
            "Harmony Companion"
        };
        let map = match (stock_maps.next(), &activities_obj) {
            (Some(map), Some(acts)) => Some(complete_remote_map(
                map,
                acts,
                &devices_obj,
                product,
                &roles,
            )),
            (_, Some(acts)) if slot <= 2 => Some(default_remote_map(
                acts,
                &devices_obj,
                product,
                &roles,
                None,
            )),
            _ => None,
        };
        if let Some(map) = map {
            out.push((format!("remote_slot{slot}_map.json"), map));
        }
    }
    Ok(Converted {
        files: out,
        devices: device_count,
        activities: activity_count,
        warnings,
    })
}

// Python's loose reading of JSON values

static NULL: Value = Value::Null;

/// `obj.get(key)`: nothing for a missing key, or when `obj` is not an object.
fn get<'a>(obj: &'a Value, key: &str) -> &'a Value {
    obj.get(key).unwrap_or(&NULL)
}

/// Python's truth of a value.
fn truthy(v: &Value) -> bool {
    match v {
        Value::Null => false,
        Value::Bool(b) => *b,
        Value::Number(n) => n.as_f64().is_some_and(|f| f != 0.0),
        Value::String(s) => !s.is_empty(),
        Value::Array(a) => !a.is_empty(),
        Value::Object(o) => !o.is_empty(),
    }
}

/// `a or b or ...`: the first true value, else the last.
fn or(values: &[&Value]) -> Value {
    values
        .iter()
        .find(|v| truthy(v))
        .or(values.last())
        .map_or(Value::Null, |v| (*v).clone())
}

/// Python's `str()` of a value.
fn py_str(v: &Value) -> String {
    match v {
        Value::Null => "None".to_owned(),
        Value::Bool(true) => "True".to_owned(),
        Value::Bool(false) => "False".to_owned(),
        Value::String(s) => s.clone(),
        Value::Number(n) => match (n.as_i64(), n.as_u64()) {
            (Some(i), _) => i.to_string(),
            (_, Some(u)) => u.to_string(),
            _ => {
                let f = n.as_f64().unwrap_or(0.0);
                if f.fract() == 0.0 && f.abs() < 1e16 {
                    format!("{f:.1}")
                } else {
                    f.to_string()
                }
            }
        },
        other => other.to_string(),
    }
}

/// Python's int of a JSON integer (a bool counts, as 0 or 1).
fn py_int_value(v: &Value) -> Option<i64> {
    match v {
        Value::Bool(b) => Some(i64::from(*b)),
        Value::Number(n) => n
            .as_i64()
            .or_else(|| n.as_u64().map(|u| i64::try_from(u).unwrap_or(i64::MAX))),
        _ => None,
    }
}

/// `_int(value, default, keep_zero)`: a number that never fails; an empty value gives the default
/// (only a missing one with `keep_zero`).
fn int_or(v: &Value, default: i64, keep_zero: bool) -> i64 {
    if v.is_null() || v.is_boolean() || (!keep_zero && !truthy(v)) {
        return default;
    }
    if let Some(i) = py_int_value(v) {
        return i;
    }
    let text = py_str(v);
    let text = text.trim();
    if let Ok(i) = text.parse::<i64>() {
        return i;
    }
    match text.parse::<f64>() {
        Ok(f) if f.is_finite() => f.trunc() as i64,
        _ => default,
    }
}

/// `int(x) if str(x).isdigit() else 0`.
fn digits_or_zero(v: &Value) -> i64 {
    let text = py_str(v);
    if !text.is_empty() && text.chars().all(|c| c.is_ascii_digit()) {
        text.parse().unwrap_or(i64::MAX)
    } else {
        0
    }
}

fn lower(v: &Value) -> String {
    py_str(v).to_lowercase()
}

fn array(v: &Value) -> &[Value] {
    v.as_array().map_or(&[], Vec::as_slice)
}

/// `str(a.get(x) or a.get(y) or "").strip()`.
fn id_of(obj: &Value, keys: &[&str]) -> String {
    let empty = Value::from("");
    let mut values: Vec<&Value> = keys.iter().map(|k| get(obj, k)).collect();
    values.push(&empty);
    py_str(&or(&values)).trim().to_owned()
}

/// `convert_hid_code`: a stock HID key code as `HID:<page>:<usage>`.
pub fn convert_hid_code(code: &Value) -> String {
    if !truthy(code) {
        return String::new();
    }
    let code = py_str(code).trim().to_owned();
    if code.starts_with("HID:") {
        return code;
    }
    let chars: Vec<char> = code.chars().collect();
    let hex = |s: &[char]| s.iter().all(char::is_ascii_hexdigit);
    let up = |s: &[char]| s.iter().collect::<String>().to_uppercase();
    // 0x<2 hex>\s*,\s*0x<4 hex>
    for i in 0..chars.len() {
        let at = |j: usize, c: char| chars.get(j) == Some(&c);
        if !(at(i, '0') && at(i + 1, 'x')) || i + 4 > chars.len() || !hex(&chars[i + 2..i + 4]) {
            continue;
        }
        let mut j = i + 4;
        while chars.get(j).is_some_and(|c| c.is_whitespace()) {
            j += 1;
        }
        if !at(j, ',') {
            continue;
        }
        j += 1;
        while chars.get(j).is_some_and(|c| c.is_whitespace()) {
            j += 1;
        }
        if at(j, '0') && at(j + 1, 'x') && j + 6 <= chars.len() && hex(&chars[j + 2..j + 6]) {
            return format!(
                "HID:{}:{}",
                up(&chars[i + 2..i + 4]),
                up(&chars[j + 2..j + 6])
            );
        }
    }
    // (<2 hex>[2 hex]<4 hex>)
    for i in 0..chars.len() {
        if chars[i] != '(' {
            continue;
        }
        for len in [8, 6] {
            let end = i + 1 + len;
            if end < chars.len() && chars[end] == ')' && hex(&chars[i + 1..end]) {
                let page = &chars[i + 1..i + 3];
                let usage = &chars[end - 4..end];
                return format!("HID:{}:{}", up(page), up(usage));
            }
        }
    }
    code
}

/// The activity's icon from its name and type.
fn activity_icon(name: &Value, kind: &Value) -> &'static str {
    let combined = format!("{} {}", py_str(name), py_str(kind)).to_lowercase();
    let any = |words: &[&str]| words.iter().any(|w| combined.contains(w));
    if any(&["shield", "nvidia"]) {
        "shield.png"
    } else if any(&["ps5", "playstation", "ps4", "ps3", "sony playstation"]) {
        "playstation.png"
    } else if any(&["switch", "nintendo", "wii"]) {
        "switch.png"
    } else if any(&["xbox", "one", "series"]) {
        "xbox.png"
    } else if any(&["apple", "appletv", "atv"]) {
        "appletv.png"
    } else if any(&["kodi", "media", "stream"]) {
        "kodi.png"
    } else if any(&["tv", "television", "watch tv"]) {
        "watch_tv.png"
    } else if any(&["movie", "cinema", "film"]) {
        "watch_movie.png"
    } else if any(&["music", "listen", "audio", "stereo"]) {
        "listen_music.png"
    } else if any(&["power", "off"]) {
        "power_off.png"
    } else {
        "generic.png"
    }
}

/// The stock `DeviceFeatures` entry of a type.
fn feature<'a>(item: &'a Value, kind: &str) -> &'a Value {
    array(get(item, "DeviceFeatures"))
        .iter()
        .find(|f| f.is_object() && get(f, "__type") == kind)
        .unwrap_or(&NULL)
}

/// Stock press actions (power, input) as Harmony-NG command steps.
fn action_steps(actions: &Value) -> Vec<Value> {
    let mut sorted: Vec<&Value> = array(actions).iter().filter(|a| a.is_object()).collect();
    sorted.sort_by_key(|a| int_or(get(a, "Order"), 0, false));
    let mut steps = Vec::new();
    for a in sorted {
        let name = or(&[
            get(a, "IRCommandName"),
            get(a, "CommandName"),
            &Value::from(""),
        ]);
        if !truthy(&name) {
            continue;
        }
        let delay = py_int_value(get(a, "Duration"))
            .filter(|d| *d > 0)
            .unwrap_or(0);
        steps.push(
            json!({"type": "Command", "command": name, "delay": delay, "order": steps.len()}),
        );
    }
    steps
}

/// `DeviceList.json` as Harmony-NG devices.
fn stock_devices(stock: &Value, warnings: &mut Vec<String>) -> Vec<Value> {
    let mut devices = Vec::new();
    for item in array(get(stock, "DevicesWithFeatures")) {
        let d = get(item, "Device");
        if !truthy(d) {
            continue;
        }
        let raw_id = id_of(d, &["Id-", "Id"]);
        if raw_id.is_empty() {
            continue;
        }
        let name = or(&[
            get(d, "Name"),
            get(d, "FriendlyName"),
            &Value::from("Device"),
        ]);
        let display = lower(&or(&[
            get(d, "DeviceTypeDisplayName"),
            get(d, "Type"),
            &Value::from(""),
        ]));
        let transport = int_or(get(d, "Transport"), TRANSPORT_IR, false);
        let is_mqtt = display.contains("mqtt");
        let is_bt = if transport & (TRANSPORT_IR | TRANSPORT_BT) != 0 {
            transport & TRANSPORT_IR == 0
        } else if transport & TRANSPORT_PLAYSTATION != 0 {
            // a PS3: harmony-ng drives it over Bluetooth, as a host paired with the PS3 profile
            true
        } else {
            let bt = display.contains("bluetooth");
            if !is_mqtt {
                warnings.push(format!(
                    "device '{}': unsupported stock transport {transport}, migrated as {}",
                    py_str(&name),
                    if bt { "BT" } else { "IR" }
                ));
            }
            bt
        };
        let kind = if is_bt {
            "BT"
        } else if is_mqtt {
            "MQTT"
        } else {
            "IR"
        };
        let mut cmd_transport = if is_bt { TRANSPORT_BT } else { TRANSPORT_IR };
        if is_bt && transport & TRANSPORT_PLAYSTATION != 0 {
            cmd_transport |= TRANSPORT_PLAYSTATION;
        }
        let control_port = int_or(get(d, "ControlPort"), 7, true);
        let power = feature(item, "PowerFeature");

        let mut commands = Vec::new();
        let (mut connect, mut disconnect) = (false, false);
        let mut skipped = Vec::new();
        let mut not_one_key = Vec::new();
        for (idx, c) in array(get(item, "Commands")).iter().enumerate() {
            let cname = or(&[get(c, "Name"), &Value::from("")]);
            if !truthy(&cname) {
                continue;
            }
            let ctt = get(c, "TransportType");
            if let Some(t) = py_int_value(ctt) {
                if t != 0 && t & cmd_transport == 0 && !is_mqtt {
                    skipped.push(py_str(&cname));
                    continue;
                }
            }
            match lower(&cname).as_str() {
                "connect" => connect = true,
                "disconnect" => disconnect = true,
                _ => {}
            }
            let mut key_code = convert_hid_code(&or(&[get(c, "KeyCode"), &Value::from("")]));
            let mut raw = convert_hid_code(&or(&[get(c, "Raw"), &Value::from("")]));
            if is_bt && key_code.starts_with("G:PlayStationBT") {
                match playstation_key(&key_code) {
                    Some(key) => {
                        raw.clone_from(&key);
                        key_code = key;
                    }
                    None => {
                        not_one_key.push(py_str(&cname));
                        continue;
                    }
                }
            }
            let mut cmd = json!({
                "name": cname,
                "id": or(&[get(c, "Id"), get(c, "Id-"), &Value::from(idx)]),
                "keyCode": key_code,
                "raw": raw,
            });
            if !is_bt && !is_mqtt {
                cmd["port"] = Value::from(control_port);
            }
            commands.push(cmd);
        }
        if is_bt {
            if !connect {
                commands.push(
                    json!({"name": "Connect", "id": 9001, "keyCode": "CONNECT", "raw": "CONNECT"}),
                );
            }
            if !disconnect {
                commands.push(json!({"name": "Disconnect", "id": 9002, "keyCode": "DISCONNECT", "raw": "DISCONNECT"}));
            }
        }
        if !skipped.is_empty() {
            warnings.push(format!(
                "device '{}': {} {} commands not migrated (device migrated as {kind}): {}",
                py_str(&name),
                skipped.len(),
                if is_bt { "IR" } else { "Bluetooth" },
                skipped.join(", ")
            ));
        }
        if !not_one_key.is_empty() {
            warnings.push(format!(
                "device '{}': {} PlayStation commands not migrated (a held key, a key sequence or \
                 a key the Hub does not send): {}",
                py_str(&name),
                not_one_key.len(),
                not_one_key.join(", ")
            ));
        }

        // discrete on/off actions are the power sequences; a toggle that is not named
        // PowerToggle/Power stands for both, a named one is the Hub's own fallback
        let mut power_on = action_steps(get(power, "PowerOnActions"));
        let mut power_off = action_steps(get(power, "PowerOffActions"));
        let toggle = action_steps(get(power, "PowerToggleActions"));
        if !toggle.is_empty()
            && power_on.is_empty()
            && power_off.is_empty()
            && !matches!(
                lower(get(&toggle[0], "command")).as_str(),
                "powertoggle" | "power"
            )
        {
            power_on = toggle.clone();
            power_off = toggle;
        }
        let bdaddr = or(&[get(d, "BTAddress"), &Value::from("")]);
        let mut dev = json!({
            "id": raw_id,
            "name": name,
            "manufacturer": or(&[get(d, "Manufacturer"), &Value::from("")]),
            "model": or(&[get(d, "Model"), &Value::from("")]),
            "type": kind,
            "controlPort": control_port,
            "icon": "",
            "interDeviceDelay": int_or(get(d, "InterDeviceDelay"), 500, false),
            "interKeyDelay": int_or(get(d, "InterKeyDelay"), 100, false),
            "holdInterKeyDelay": int_or(get(d, "HoldInterKeyDelay"), 200, false),
            "defaultInterDeviceDelay": int_or(get(d, "DefaultInterDeviceDelay"), 500, false),
            "powerOnDelay": int_or(&or(&[get(power, "PowerOnDelay"), get(d, "PowerOnDelay")]), 1500, false),
            "isPowerAlwaysOn": truthy(get(power, "IsPowerAlwaysOn")),
            "bdaddr": bdaddr,
            "btHost": bdaddr,
            "btAutoReconnect": if is_bt { 1 } else { -1 },
            "btReconnectDurationSec": 0,
            "btReconnectDelaySec": -1,
            "btTriggerDeviceId": "",
            "btTriggerCommandName": "",
            "powerOnSequence": power_on,
            "powerOffSequence": power_off,
            "commands": commands,
        });
        let press_min = get(d, "PressMinRepeats");
        if let (false, Some(n)) = (press_min.is_boolean(), py_int_value(press_min)) {
            if n >= 0 && !is_bt {
                dev["pressMinRepeats"] = Value::from(n.min(PRESS_MIN_REPEATS_MAX));
            }
        }
        if is_mqtt {
            dev["mqttEnabled"] = Value::Bool(true);
            dev["mqttTopic"] = Value::from("{base_topic}/button/{device}/{command}");
            dev["mqttPulseMs"] = Value::from(1000);
        }
        devices.push(dev);
    }
    devices
}

/// A device's inputs: the delay, the stock input type, and each input's steps by lower-case name.
struct DeviceInputs {
    delay: i64,
    kind: Value,
    inputs: HashMap<String, Vec<Value>>,
    name: Value,
}

fn device_inputs(stock: &Value) -> HashMap<String, DeviceInputs> {
    let mut out = HashMap::new();
    for item in array(get(stock, "DevicesWithFeatures")) {
        let d = get(item, "Device");
        let did = id_of(d, &["Id-", "Id"]);
        let feat = feature(item, "InputFeature");
        if did.is_empty() || !truthy(feat) {
            continue;
        }
        let mut inputs = HashMap::new();
        for inp in array(get(feat, "Inputs")) {
            let name = id_of(inp, &["InputName"]);
            if !name.is_empty() {
                inputs
                    .entry(name.to_lowercase())
                    .or_insert_with(|| action_steps(get(inp, "Actions")));
            }
        }
        let name = or(&[get(d, "Name"), &Value::from(did.clone())]);
        out.insert(
            did,
            DeviceInputs {
                delay: int_or(get(feat, "InputDelay"), 0, false),
                kind: get(feat, "InputType").clone(),
                inputs,
                name,
            },
        );
    }
    out
}

/// The roles in power-on order.
fn sorted_roles(a: &Value, objects_only: bool) -> Vec<&Value> {
    let mut roles: Vec<&Value> = array(get(a, "Roles"))
        .iter()
        .filter(|r| !objects_only || r.is_object())
        .collect();
    roles.sort_by_key(|r| int_or(&or(&[get(r, "PowerOnOrder"), get(r, "order")]), 999, false));
    roles
}

fn role_device(r: &Value) -> String {
    id_of(r, &["DeviceId-", "DeviceId", "deviceId"])
}

/// The steps that select each role's input, in power-on order.
fn input_steps(
    a: &Value,
    inputs: &HashMap<String, DeviceInputs>,
    warnings: &mut Vec<String>,
) -> Vec<Value> {
    let mut steps = Vec::new();
    let mut done = Vec::new();
    for r in sorted_roles(a, true) {
        let did = role_device(r);
        let sel = or(&[get(r, "SelectedInput"), &json!({})]);
        let name = if sel.is_object() {
            id_of(&sel, &["Name"])
        } else {
            String::new()
        };
        if did.is_empty() || name.is_empty() || done.contains(&did) {
            continue;
        }
        done.push(did.clone());
        let Some(dev) = inputs.get(&did) else {
            continue;
        };
        let actions = match dev.inputs.get(&name.to_lowercase()) {
            Some(a) if !a.is_empty() => a,
            _ => {
                warnings.push(format!(
                    "activity '{}': input '{name}' on '{}' not migrated (no direct input \
                     commands, stock InputType {})",
                    py_str(get(a, "Name")),
                    py_str(&dev.name),
                    py_str(&dev.kind)
                ));
                continue;
            }
        };
        let delay = if dev.delay > 0 {
            dev.delay
        } else {
            DEFAULT_INPUT_STEP_DELAY_MS
        };
        for st in actions {
            let own = int_or(get(st, "delay"), 0, false);
            steps.push(json!({
                "type": "Command",
                "deviceId": did,
                "command": get(st, "command"),
                "delay": if own != 0 { own } else { delay },
            }));
        }
    }
    steps
}

/// The entries of `ActivityList.json`.
fn stock_activity_entries(stock: &Value) -> Vec<&Value> {
    array(get(stock, "Activities"))
        .iter()
        .filter_map(|entry| match entry.as_object() {
            Some(o) if o.contains_key("Activity") => o.get("Activity"),
            _ => Some(entry),
        })
        .filter(|a| a.is_object())
        .collect()
}

/// `{activity id: {role type: stock device id}}`.
fn stock_activity_roles(
    stock: &Value,
    id_map: &HashMap<String, String>,
) -> HashMap<String, HashMap<String, String>> {
    let mut out = HashMap::new();
    for a in stock_activity_entries(stock) {
        let Some(new_id) = id_map.get(&id_of(a, &["Id-", "Id"])) else {
            continue;
        };
        let mut roles = HashMap::new();
        for r in sorted_roles(a, true) {
            let did = role_device(r);
            if truthy(get(r, "__type")) && !did.is_empty() {
                roles.entry(py_str(get(r, "__type"))).or_insert(did);
            }
        }
        out.insert(new_id.clone(), roles);
    }
    out
}

/// One stock start or stop action as a step (`order` given by the caller).
fn sequence_step(s: &Value, idx: usize, ids: &[&str], order: i64) -> Value {
    let cname = or(&[
        get(s, "command"),
        get(s, "CommandName"),
        get(s, "Command"),
        &Value::from(""),
    ]);
    let stype = lower(&or(&[get(s, "type"), get(s, "Type"), &Value::from("")]));
    let is_switched =
        matches!(stype.as_str(), "switched" | "activityswitched") || lower(&cname) == "switched";
    let is_delay = stype == "delay" || get(s, "__type") == "DelayActivityAction";
    let mut raw_delay = get(s, "delay").clone();
    if raw_delay.is_null() {
        raw_delay = or(&[
            get(s, "delay_ms"),
            get(s, "delayMs"),
            get(s, "Delay"),
            get(s, "Duration"),
            &Value::from(0),
        ]);
    }
    let mut id_values: Vec<&Value> = ids.iter().map(|k| get(s, k)).collect();
    let idx_value = Value::from(idx);
    id_values.push(&idx_value);
    json!({
        "id": or(&id_values),
        "type": if is_switched { "Switched" } else if is_delay { "Delay" } else { "Command" },
        "deviceId": py_str(&or(&[get(s, "DeviceId-"), get(s, "DeviceId"), get(s, "deviceId"), &Value::from("0")])),
        "command": if is_switched { Value::from("Switched") } else { cname },
        "delay": digits_or_zero(&raw_delay),
        "order": order,
    })
}

/// `ActivityList.json` as Harmony-NG activities with short ids, and the old -> new id map.
fn stock_activities(
    stock: &Value,
    device_list: &Value,
    warnings: &mut Vec<String>,
) -> (Vec<Value>, HashMap<String, String>) {
    let inputs = device_inputs(device_list);
    let mut activities = Vec::new();
    let mut id_map = HashMap::new();
    let mut next_id = 1;
    for a in stock_activity_entries(stock) {
        let old_id = id_of(a, &["Id-", "Id"]);
        if old_id.is_empty() || old_id == "0" {
            continue;
        }
        let new_id = if old_id == "-1" {
            "-1".to_owned()
        } else {
            next_id += 1;
            (next_id - 1).to_string()
        };
        id_map.insert(old_id, new_id.clone());
        let name = or(&[
            get(a, "Name"),
            &Value::from(if new_id == "-1" {
                "PowerOff"
            } else {
                "Activity"
            }),
        ]);
        let kind = or(&[
            get(a, "SuggestedDisplay"),
            get(a, "Type"),
            &Value::from("Generic"),
        ]);
        let order = int_or(&or(&[get(a, "ActivityOrder"), get(a, "Order")]), 0, false);
        let icon = or(&[get(a, "Icon"), &Value::from(activity_icon(&name, &kind))]);
        let mut device_ids: Vec<String> = Vec::new();
        for r in sorted_roles(a, false) {
            let did = role_device(r);
            if !did.is_empty() && !device_ids.contains(&did) {
                device_ids.push(did);
            }
        }

        let mut start = Vec::new();
        for mut st in input_steps(a, &inputs, warnings) {
            st["id"] = Value::from(9000 + start.len());
            st["order"] = Value::from(start.len());
            start.push(st);
        }
        let start_seq = or(&[
            get(a, "startSequence"),
            get(a, "StartSequence"),
            get(a, "EnterActions"),
            &json!([]),
        ]);
        for (idx, s) in array(&start_seq).iter().enumerate() {
            let order = start.len() as i64;
            start.push(sequence_step(s, idx, &["Id", "id"], order));
        }
        let stop_seq = or(&[
            get(a, "stopSequence"),
            get(a, "StopSequence"),
            get(a, "LeaveActions"),
            &json!([]),
        ]);
        let stop: Vec<Value> = array(&stop_seq)
            .iter()
            .enumerate()
            .map(|(idx, s)| {
                let order = int_or(
                    &or(&[get(s, "Order"), get(s, "ActionOrder")]),
                    idx as i64,
                    false,
                );
                sequence_step(s, idx, &["Id", "id"], order)
            })
            .collect();
        activities.push(json!({
            "id": new_id,
            "name": name,
            "type": kind,
            "icon": icon,
            "order": order,
            "deviceIds": device_ids,
            "startSequence": start,
            "stopSequence": stop,
        }));
    }
    (activities, id_map)
}

const DEVICE_REF_KEYS: [&str; 5] = [
    "deviceId",
    "DeviceId",
    "DeviceId-",
    "btTriggerDeviceId",
    "targetDevice",
];

/// Rewrites the device id references in a value.
fn remap_device_refs(v: &mut Value, dev_map: &HashMap<String, String>) {
    match v {
        Value::Object(o) => {
            for (k, val) in o.iter_mut() {
                let new = DEVICE_REF_KEYS
                    .contains(&k.as_str())
                    .then(|| dev_map.get(&py_str(val)))
                    .flatten();
                match new {
                    Some(new) => *val = Value::from(new.clone()),
                    None => remap_device_refs(val, dev_map),
                }
            }
        }
        Value::Array(a) => a.iter_mut().for_each(|x| remap_device_refs(x, dev_map)),
        _ => {}
    }
}

/// Gives the stock devices short ids ("1", "2", ...: the RF protocol carries 4 bytes of an id),
/// with every reference to them; returns the old -> new map.
fn shorten_device_ids(
    devices: &mut [Value],
    activities: Option<&mut Vec<Value>>,
) -> HashMap<String, String> {
    let mut dev_map = HashMap::new();
    let mut next = 1;
    for d in devices.iter() {
        let old = py_str(d.get("id").unwrap_or(&Value::from("")));
        if !old.is_empty() {
            dev_map.insert(old, next.to_string());
            next += 1;
        }
    }
    if dev_map.is_empty() {
        return dev_map;
    }
    for d in devices.iter_mut() {
        remap_device_refs(d, &dev_map);
        let old = py_str(d.get("id").unwrap_or(&Value::from("")));
        if let Some(new) = dev_map.get(&old) {
            d["id"] = Value::from(new.clone());
        }
    }
    for a in activities.into_iter().flatten() {
        remap_device_refs(a, &dev_map);
        let ids: Vec<Value> = array(get(a, "deviceIds"))
            .iter()
            .map(|did| {
                let did = py_str(did);
                Value::from(dev_map.get(&did).cloned().unwrap_or(did))
            })
            .collect();
        a["deviceIds"] = Value::Array(ids);
    }
    dev_map
}

/// The devices by id, in the list's order (a later device of an id replaces an earlier one, in
/// its place).
fn devices_by_id(devices: &[Value]) -> Vec<(String, &Value)> {
    let mut out: Vec<(String, &Value)> = Vec::new();
    for d in devices {
        let id = py_str(get(d, "id"));
        match out.iter_mut().find(|(k, _)| *k == id) {
            Some(slot) => slot.1 = d,
            None => out.push((id, d)),
        }
    }
    out
}

fn device_in<'a>(devs: &[(String, &'a Value)], id: &str) -> Option<&'a Value> {
    devs.iter().find(|(k, _)| k == id).map(|(_, d)| *d)
}

/// The device's command of one of these names (any case), as it is named on the device.
fn find_command(dev: Option<&Value>, candidates: &[String]) -> Option<Value> {
    let dev = dev.filter(|d| truthy(d))?;
    let mut names: HashMap<String, Value> = HashMap::new();
    for c in array(get(dev, "commands")) {
        let key = match c.get("name") {
            Some(n) => lower(n),
            None => String::new(),
        };
        names.insert(key, get(c, "name").clone());
    }
    candidates
        .iter()
        .find_map(|cand| names.get(&cand.to_lowercase()))
        .filter(|v| truthy(v))
        .cloned()
}

/// Warns about power and activity steps whose command is not on their device.
fn check_step_commands(
    devices: &[Value],
    activities: Option<&[Value]>,
    warnings: &mut Vec<String>,
) {
    let devs = devices_by_id(devices);
    let mut check = |place: String, did: &str, steps: &Value| {
        for st in array(steps) {
            let kind = match st.get("type") {
                Some(t) => lower(t),
                None => "command".to_owned(),
            };
            if kind != "command" && kind != "ircommand" {
                continue;
            }
            let target = py_str(&or(&[get(st, "deviceId"), &Value::from(did)]));
            if let Some(dev) = device_in(&devs, &target) {
                let command = py_str(&or(&[get(st, "command"), &Value::from("")]));
                if find_command(Some(dev), &[command]).is_none() {
                    warnings.push(format!(
                        "{place}: step '{}' not found on device '{}'",
                        py_str(get(st, "command")),
                        py_str(get(dev, "name"))
                    ));
                }
            }
        }
    };
    for (did, d) in &devs {
        let name = py_str(get(d, "name"));
        check(
            format!("device '{name}' power on"),
            did,
            get(d, "powerOnSequence"),
        );
        check(
            format!("device '{name}' power off"),
            did,
            get(d, "powerOffSequence"),
        );
    }
    for a in activities.unwrap_or(&[]) {
        let name = py_str(get(a, "name"));
        check(
            format!("activity '{name}' start"),
            "",
            get(a, "startSequence"),
        );
        check(
            format!("activity '{name}' stop"),
            "",
            get(a, "stopSequence"),
        );
    }
}

fn button_entry(device_id: &str, command: Value) -> Value {
    json!({"type": "command", "action": "device_cmd", "deviceId": device_id, "command": command})
}

/// The hub buttons of a default map and the stock command names to try for each, in order.
fn default_button_commands() -> Vec<(String, Vec<&'static str>)> {
    let mut list: Vec<(String, Vec<&str>)> = [
        ("VolumeUp", vec!["VolumeUp"]),
        ("VolumeDown", vec!["VolumeDown"]),
        ("VolumeMute", vec!["Mute", "VolumeMute"]),
        ("ChannelUp", vec!["ChannelUp", "PageUp"]),
        ("ChannelDown", vec!["ChannelDown", "PageDown"]),
        ("DirectionUp", vec!["DirectionUp"]),
        ("DirectionDown", vec!["DirectionDown"]),
        ("DirectionLeft", vec!["DirectionLeft"]),
        ("DirectionRight", vec!["DirectionRight"]),
        ("Select", vec!["Select", "OK"]),
        ("Back", vec!["Back", "Return", "PrevChannel"]),
        ("Exit", vec!["Exit"]),
        ("Menu", vec!["Menu"]),
        ("Guide", vec!["Guide"]),
        ("Info", vec!["Info"]),
        ("Play", vec!["Play"]),
        ("Pause", vec!["Pause"]),
        ("Stop", vec!["Stop"]),
        ("Rewind", vec!["Rewind"]),
        ("FastForward", vec!["FastForward"]),
        ("Record", vec!["Record"]),
        ("Dvr", vec!["DVR"]),
        ("Live", vec!["Live", "LiveTV"]),
        ("Red", vec!["Red"]),
        ("Green", vec!["Green"]),
        ("Yellow", vec!["Yellow"]),
        ("Blue", vec!["Blue"]),
    ]
    .into_iter()
    .map(|(b, c)| (b.to_owned(), c))
    .collect();
    const DIGITS: [&str; 10] = ["0", "1", "2", "3", "4", "5", "6", "7", "8", "9"];
    for (i, d) in DIGITS.iter().enumerate() {
        list.push((format!("Number{i}"), vec![d]));
    }
    list.push(("NumberPlus".to_owned(), vec!["-", ".", "*", "NumberPlus"]));
    list.push((
        "NumberEnter".to_owned(),
        vec!["Enter", "NumberEnter", "#", "ENT"],
    ));
    list
}

fn is_channel_button(button: &str) -> bool {
    matches!(
        button,
        "ChannelUp" | "ChannelDown" | "NumberPlus" | "NumberEnter"
    ) || (button.len() == 7
        && button.starts_with("Number")
        && button.as_bytes()[6].is_ascii_digit())
}

/// A remote map from the activities' devices, for activities without a stock map: volume keys to
/// the Volume role's device, channel keys to the ChannelChanging role's, the rest to the main
/// device (PlayGame, PlayMovie, ... Display); otherwise the first device with the command.
pub fn default_remote_map(
    activities_obj: &Value,
    devices_obj: &Value,
    remote_name: &str,
    roles: &HashMap<String, HashMap<String, String>>,
    only: Option<&[String]>,
) -> Value {
    let devs = devices_by_id(array(get(devices_obj, "devices")));
    let no_roles = HashMap::new();
    let mut mappings = Map::new();
    for act in array(get(activities_obj, "activities")) {
        let aid = py_str(get(act, "id"));
        if only.is_some_and(|o| !o.contains(&aid)) {
            continue;
        }
        let dev_ids: Vec<String> = array(get(act, "deviceIds"))
            .iter()
            .map(py_str)
            .filter(|d| device_in(&devs, d).is_some())
            .collect();
        let act_roles = roles.get(&aid).unwrap_or(&no_roles);
        let main_dev = MAIN_ROLE_TYPES
            .iter()
            .filter_map(|r| act_roles.get(*r))
            .find(|d| device_in(&devs, d).is_some())
            .cloned();
        let mut buttons = Map::new();
        for (button, candidates) in default_button_commands() {
            let preferred = if VOLUME_BUTTONS.contains(&button.as_str()) {
                act_roles.get("VolumeActivityRole").cloned()
            } else if is_channel_button(&button) {
                act_roles
                    .get("ChannelChangingActivityRole")
                    .filter(|d| !d.is_empty())
                    .cloned()
                    .or_else(|| main_dev.clone())
            } else {
                main_dev.clone()
            };
            let mut order: Vec<String> = Vec::new();
            if let Some(p) = preferred.as_ref().filter(|p| device_in(&devs, p).is_some()) {
                order.push(p.clone());
            }
            order.extend(
                dev_ids
                    .iter()
                    .filter(|d| Some(*d) != preferred.as_ref())
                    .cloned(),
            );
            if button == "NumberPlus" || button == "NumberEnter" {
                // the dash and Enter keys go to the digits' device, none without digits
                order = (0..10)
                    .filter_map(|i| buttons.get(&format!("Number{i}")))
                    .map(|e| py_str(get(e, "deviceId")))
                    .take(1)
                    .collect();
            }
            let candidates: Vec<String> = candidates.iter().map(|c| (*c).to_owned()).collect();
            for did in order {
                if let Some(cmd) = find_command(device_in(&devs, &did), &candidates) {
                    buttons.insert(button.clone(), button_entry(&did, cmd));
                    break;
                }
            }
        }
        mappings.insert(aid, Value::Object(buttons));
    }
    json!({"remote": remote_name, "activities": mappings, "devices": {}})
}

/// The stock remote maps that get a slot: the first [`REMOTE_SLOT_MAX`], a warning for each other.
fn fit_remote_maps(mut maps: Vec<Value>, warnings: &mut Vec<String>) -> Vec<Value> {
    for extra in maps.iter().skip(REMOTE_SLOT_MAX) {
        let name = or(&[get(extra, "remote"), &Value::from("stock remote")]);
        warnings.push(format!(
            "{}: only {REMOTE_SLOT_MAX} RF slots are imported, map skipped",
            lower(&name)
        ));
    }
    maps.truncate(REMOTE_SLOT_MAX);
    maps
}

/// Adds default maps for the activities a stock map has no buttons for.
fn complete_remote_map(
    mut map: Value,
    activities_obj: &Value,
    devices_obj: &Value,
    remote_name: &str,
    roles: &HashMap<String, HashMap<String, String>>,
) -> Value {
    let has = |aid: &str| map.get("activities").and_then(|a| a.get(aid)).is_some();
    let missing: Vec<String> = array(get(activities_obj, "activities"))
        .iter()
        .map(|a| py_str(get(a, "id")))
        .filter(|aid| !has(aid))
        .collect();
    if !missing.is_empty() {
        let defaults = default_remote_map(
            activities_obj,
            devices_obj,
            remote_name,
            roles,
            Some(&missing),
        );
        if let (Some(acts), Some(Value::Object(add))) = (
            map.get_mut("activities").and_then(Value::as_object_mut),
            defaults.get("activities").cloned(),
        ) {
            acts.extend(add);
        }
    }
    map["remote"] = Value::from(remote_name);
    map
}

/// `<remote model>Activity<id>`, `<remote model>Device<id>` or `<remote model>Root` (the
/// identifier's end): (remote model, kind, id).
fn map_identifier(ident: &str) -> Option<(String, &'static str, String)> {
    let digits_before = |end: usize| -> String {
        let bytes = ident.as_bytes();
        let mut start = end;
        while start > 0 && bytes[start - 1].is_ascii_digit() {
            start -= 1;
        }
        ident[start..end].to_owned()
    };
    if let Some(head) = ident.strip_suffix("Root") {
        return Some((digits_before(head.len()), "Root", String::new()));
    }
    let body = ident.trim_end_matches(|c: char| c.is_ascii_digit());
    let number_len = ident.len() - body.len();
    if number_len == 0 {
        return None;
    }
    let (body, minus) = match body.strip_suffix('-') {
        Some(b) => (b, "-"),
        None => (body, ""),
    };
    let id = format!("{minus}{}", &ident[ident.len() - number_len..]);
    for kind in ["Activity", "Device"] {
        if let Some(head) = body.strip_suffix(kind) {
            return Some((digits_before(head.len()), kind, id));
        }
    }
    None
}

/// An on-screen button with its place: (function group, index in the menu, place in the map).
type OnScreen = ((i64, i64, usize), Value);

/// The Hub's `PS3:<hex>` for a stock PlayStation Bluetooth command that is one key press.
///
/// Stock sends the BD Remote's input report: `G:PlayStationBT 26 Bit:(0xa101 <3 bytes of gamepad
/// keys> <key code> ...)()(<the release>):3`; the Hub builds the gamepad bytes from the key code.
/// `None` for a key held for a time or a sequence of keys (the report list starts with a delay),
/// and for a key code the Hub does not send.
pub fn playstation_key(code: &str) -> Option<String> {
    let rest = code.strip_prefix("G:PlayStationBT")?;
    // Python's \b: no word character next
    if rest
        .chars()
        .next()
        .is_some_and(|c| c.is_alphanumeric() || c == '_')
    {
        return None;
    }
    let report = rest[rest.find('(')? + 1..].strip_prefix("0xa101")?;
    let hex = report.get(..8)?;
    if !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    let key = u8::from_str_radix(&hex[6..], 16).ok()?;
    PS3_KEY_CODES
        .contains(&key)
        .then(|| format!("PS3:{}", hex[6..].to_ascii_uppercase()))
}

/// One stock remote's maps as they are built.
struct RemoteBuild {
    id: String,
    activities: Map<String, Value>,
    devices: Map<String, Value>,
    screen: Vec<(String, Vec<Value>)>,
    pad_count: usize,
}

/// One gesture of the stock gesture pad: its action binds the activity's key of the same name; a
/// hold or double tap is counted as dropped.
#[allow(clippy::too_many_arguments)]
fn import_gesture(
    b: &Value,
    kind: &str,
    label: &str,
    target: &mut Map<String, Value>,
    devs: &[(String, &Value)],
    dev_map: &HashMap<String, String>,
    dropped: &mut BTreeMap<&'static str, usize>,
    warnings: &mut Vec<String>,
) {
    let mut drop = |what: &'static str| *dropped.entry(what).or_insert(0) += 1;
    let key_name = lower(&or(&[get(b, "ButtonKey"), &Value::from("")]));
    let key = STOCK_GESTURE_KEYS
        .iter()
        .find(|k| k.to_lowercase() == key_name);
    if int_or(get(b, "ButtonState"), 1, false) == STOCK_GESTURE_REMOVED {
        return; // cleared on the remote, whatever action it still carries
    }
    let Some(key) = key.filter(|_| kind == "Activity") else {
        drop("gestures");
        return;
    };
    if truthy(get(b, "ButtonLongPressAction")) {
        drop("gesture holds");
    }
    if truthy(get(b, "ButtonDoublePressAction")) {
        drop("gesture double taps");
    }
    let act = get(b, "ButtonAction");
    if !truthy(act) {
        return;
    }
    if get(act, "__type") != "ButtonCommandAction" {
        drop("non-command gestures");
        return;
    }
    let raw = py_str(get(act, "DeviceId-"));
    let did = dev_map.get(&raw).cloned().unwrap_or(raw);
    let name = py_str(&or(&[get(act, "CommandName"), &Value::from("")]));
    match find_command(device_in(devs, &did), &[name]) {
        Some(cmd) => {
            target.insert((*key).to_owned(), button_entry(&did, cmd));
        }
        None => warnings.push(format!(
            "{label}: gesture {key}: command '{}' not found on device {did}, skipped",
            py_str(get(act, "CommandName"))
        )),
    }
}

/// `MapList.json`'s button maps as `hub_rf` remote maps, one per stock remote, the remote with
/// screen buttons first: activity maps by activity, device maps by device, an activity's screen
/// buttons as its `screen_buttons` except its number pad (the keys `Number0`..`Number9`,
/// `NumberPlus` and `NumberEnter`), a Root map's activity keys as the `-1` entry, and the
/// gesture pad as the activity's gesture keys.
pub fn stock_remote_maps(
    stock: &Value,
    devices_obj: &Value,
    dev_map: &HashMap<String, String>,
    act_map: &HashMap<String, String>,
    warnings: &mut Vec<String>,
) -> Vec<Value> {
    let devs = devices_by_id(array(get(devices_obj, "devices")));
    let mut remotes: Vec<RemoteBuild> = Vec::new();

    for bm in array(get(stock, "ButtonMaps")) {
        if !bm.is_object() {
            continue;
        }
        let ident = py_str(&or(&[get(bm, "ButtonMapIdentifier"), &Value::from("")]));
        let Some((model, kind, number)) = map_identifier(&ident) else {
            continue;
        };
        let ctx = if kind == "Root" {
            "-1".to_owned()
        } else {
            let found = if kind == "Activity" {
                act_map.get(&number)
            } else {
                dev_map.get(&number)
            };
            match found.filter(|c| !c.is_empty()) {
                Some(c) => c.clone(),
                None => {
                    warnings.push(format!(
                        "button map {ident}: unknown {} {number}, skipped",
                        kind.to_lowercase()
                    ));
                    continue;
                }
            }
        };
        let rid = if model.is_empty() {
            py_str(&or(&[
                get(bm, "RemoteId-"),
                get(bm, "RemoteId"),
                &Value::from("0"),
            ]))
        } else {
            model
        };
        let ri = match remotes.iter().position(|r| r.id == rid) {
            Some(i) => i,
            None => {
                remotes.push(RemoteBuild {
                    id: rid.clone(),
                    activities: Map::new(),
                    devices: Map::new(),
                    screen: Vec::new(),
                    pad_count: 0,
                });
                remotes.len() - 1
            }
        };
        let rmap = &mut remotes[ri];
        let maps = if kind == "Device" {
            &mut rmap.devices
        } else {
            &mut rmap.activities
        };
        let mut target = match maps.remove(&ctx) {
            Some(Value::Object(o)) => o,
            _ => Map::new(),
        };
        let label = if kind == "Root" {
            "root map".to_owned()
        } else {
            format!("{} {ctx}", kind.to_lowercase())
        };
        let mut dropped: BTreeMap<&'static str, usize> = BTreeMap::new();
        let mut soft: Vec<OnScreen> = Vec::new();
        let mut numpad: Vec<(&'static str, Value, OnScreen)> = Vec::new();
        let mut root_commands = 0;

        for (pos, b) in array(get(bm, "Buttons")).iter().enumerate() {
            if !b.is_object() {
                continue;
            }
            let act = or(&[get(b, "ButtonAction"), &json!({})]);
            let btype = get(b, "__type");
            if btype == "GestureRemoteButton" {
                import_gesture(
                    b,
                    kind,
                    &label,
                    &mut target,
                    &devs,
                    dev_map,
                    &mut dropped,
                    warnings,
                );
                continue;
            }
            let (entry, cmd) =
                if get(&act, "__type") == "ButtonActivityAction" && btype == "HardRemoteButton" {
                    match act_map.get(&py_str(get(&act, "ActivityId-"))) {
                        Some(aid) if !aid.is_empty() => (
                            json!({"action": "activity_start", "activityId": aid}),
                            Value::Null,
                        ),
                        _ => {
                            warnings.push(format!(
                                "{label}: key '{}' starts unknown activity {}, skipped",
                                py_str(get(b, "ButtonKey")),
                                py_str(get(&act, "ActivityId-"))
                            ));
                            continue;
                        }
                    }
                } else if get(&act, "__type") != "ButtonCommandAction" {
                    *dropped.entry("non-command buttons").or_insert(0) += 1;
                    continue;
                } else if kind == "Root" {
                    root_commands += 1;
                    continue;
                } else {
                    let raw = py_str(get(&act, "DeviceId-"));
                    let did = dev_map.get(&raw).cloned().unwrap_or(raw);
                    let name = py_str(&or(&[get(&act, "CommandName"), &Value::from("")]));
                    match find_command(device_in(&devs, &did), &[name]) {
                        Some(cmd) => (button_entry(&did, cmd.clone()), cmd),
                        None => {
                            warnings.push(format!(
                                "{label}: command '{}' not found on device {did}, skipped",
                                py_str(get(&act, "CommandName"))
                            ));
                            continue;
                        }
                    }
                };
            if btype == "HardRemoteButton" {
                let key = py_str(&or(&[get(b, "ButtonKey"), &Value::from("")]));
                let lower_key = key.to_lowercase();
                if STOCK_GESTURE_KEYS
                    .iter()
                    .any(|g| g.to_lowercase() == lower_key)
                {
                    // the stock config copies the gestures to the Smart Control's maps as keys
                    // it does not have
                    *dropped.entry("gestures").or_insert(0) += 1;
                    continue;
                }
                let hub_key = if lower_key == "prevchannel" {
                    Some("Back")
                } else {
                    HUB_BUTTON_NAMES
                        .iter()
                        .find(|n| n.to_lowercase() == lower_key)
                        .copied()
                };
                let Some(hub_key) = hub_key else {
                    warnings.push(format!(
                        "{label}: stock key '{key}' has no hub_rf button name, skipped"
                    ));
                    continue;
                };
                target.insert(hub_key.to_owned(), entry);
                if truthy(get(b, "ButtonLongPressAction"))
                    || truthy(get(b, "ButtonDoublePressAction"))
                {
                    *dropped.entry("long/double presses").or_insert(0) += 1;
                }
            } else if btype == "SoftRemoteButton" {
                if kind != "Activity" {
                    continue;
                }
                let group = int_or(get(b, "FunctionGroupType"), 0, false);
                let pad_key =
                    numpad_key(&lower(&or(&[get(&act, "CommandName"), &Value::from("")])));
                let menu = or(&[get(b, "MenuItem"), &json!({})]);
                let label_text: String = py_str(&or(&[get(b, "TextOnRemote"), &cmd]))
                    .chars()
                    .take(12)
                    .collect();
                let mut shown = entry.clone();
                shown["label"] = Value::from(label_text);
                let on_screen = (
                    (group, int_or(get(&menu, "IndexInMenu"), 0, false), pos),
                    shown,
                );
                match pad_key {
                    Some(k) if group == STOCK_NUMPAD_GROUP => numpad.push((k, entry, on_screen)),
                    _ => soft.push(on_screen),
                }
            } else {
                *dropped.entry("other buttons").or_insert(0) += 1;
            }
        }

        // a pad button binds its key unless a hard key of that name won; of two pad buttons for
        // one key the last wins; a button without a key stays on screen
        let mut pad_keys = 0;
        for (pad_key, pad_entry, on_screen) in numpad.into_iter().rev() {
            if target.contains_key(pad_key) {
                soft.push(on_screen);
            } else {
                target.insert(pad_key.to_owned(), pad_entry);
                pad_keys += 1;
            }
        }
        rmap.pad_count += pad_keys;
        let has_soft = !soft.is_empty();
        if has_soft {
            soft.sort_by_key(|(k, _)| *k);
            let items: Vec<Value> = soft.into_iter().map(|(_, e)| e).collect();
            match rmap.screen.iter_mut().find(|(c, _)| *c == ctx) {
                Some(slot) => slot.1 = items,
                None => rmap.screen.push((ctx.clone(), items)),
            }
        }
        if !target.is_empty() || has_soft {
            // a map with nothing left to import counts as none (and is not put back)
            let maps = if kind == "Device" {
                &mut rmap.devices
            } else {
                &mut rmap.activities
            };
            maps.insert(ctx.clone(), Value::Object(target));
        }
        if root_commands > 0 {
            warnings.push(format!(
                "stock remote {rid}: {root_commands} device command key(s) of its root map not \
                 imported: hub_rf would send them in every activity that leaves the key unmapped"
            ));
        }
        if !dropped.is_empty() {
            let list: Vec<String> = dropped.iter().map(|(k, n)| format!("{n} {k}")).collect();
            warnings.push(format!(
                "{label}: not supported by hub_rf, dropped: {}",
                list.join(", ")
            ));
        }
    }

    let mut maps: Vec<(usize, Value)> = Vec::new();
    for mut r in remotes {
        let mut count = r.pad_count;
        if !r.screen.is_empty() {
            let per_act = (SCREEN_BUTTONS_PER_REMOTE / r.screen.len()).max(1);
            for (ctx, mut items) in std::mem::take(&mut r.screen) {
                count += items.len();
                if items.len() > per_act {
                    warnings.push(format!(
                        "activity {ctx}: {} screen buttons, kept the first {per_act} (config push \
                         limit {SCREEN_BUTTONS_PER_REMOTE} per remote)",
                        items.len()
                    ));
                    items.truncate(per_act);
                }
                let act = r
                    .activities
                    .entry(ctx)
                    .or_insert_with(|| Value::Object(Map::new()));
                act["screen_buttons"] = Value::Array(items);
            }
        }
        maps.push((
            count,
            json!({
                "activities": r.activities,
                "devices": r.devices,
                "remote": format!("Stock remote {}", r.id),
            }),
        ));
    }
    maps.sort_by_key(|(count, _)| std::cmp::Reverse(*count));
    maps.into_iter().map(|(_, m)| m).collect()
}

/// The number pad key a stock pad button's command name binds.
fn numpad_key(name: &str) -> Option<&'static str> {
    const DIGITS: [&str; 10] = [
        "Number0", "Number1", "Number2", "Number3", "Number4", "Number5", "Number6", "Number7",
        "Number8", "Number9",
    ];
    match name {
        "-" | "." | "*" | "numberplus" => Some("NumberPlus"),
        "enter" | "numberenter" | "#" | "ent" => Some("NumberEnter"),
        d if d.len() == 1 && d.as_bytes()[0].is_ascii_digit() => {
            Some(DIGITS[usize::from(d.as_bytes()[0] - b'0')])
        }
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const CASES: &str = include_str!("../../tests/fixtures/stock_setup_cases.json");

    fn string_map(v: &Value) -> HashMap<String, String> {
        v.as_object()
            .map(|o| o.iter().map(|(k, v)| (k.clone(), py_str(v))).collect())
            .unwrap_or_default()
    }

    fn roles_of(v: &Value) -> HashMap<String, HashMap<String, String>> {
        v.as_object()
            .map(|o| o.iter().map(|(k, v)| (k.clone(), string_map(v))).collect())
            .unwrap_or_default()
    }

    fn text(v: &Value) -> Option<String> {
        v.as_str().map(str::to_owned)
    }

    /// Compares one recorded case; the differences, empty when it is the same.
    fn check(case: &Value) -> Vec<String> {
        let name = py_str(get(case, "name"));
        let mut bad = Vec::new();
        let mut same = |what: &str, got: &Value, want: &Value| {
            if got != want {
                bad.push(format!(
                    "{name}: {what} differs\n  got:  {}\n  want: {}",
                    serde_json::to_string(got).unwrap_or_default(),
                    serde_json::to_string(want).unwrap_or_default()
                ));
            }
        };
        match get(case, "kind").as_str() {
            Some("stock") => {
                let inputs = get(case, "inputs");
                let files = StockFiles {
                    device_list: text(get(inputs, "DeviceList.json")).unwrap_or_default(),
                    activity_list: text(get(inputs, "ActivityList.json")),
                    map_list: text(get(inputs, "MapList.json")),
                };
                match (convert(&files), case.get("error")) {
                    (Err(_), Some(_)) => {}
                    (Err(e), None) => same("result", &Value::from(e.to_string()), &json!("files")),
                    (Ok(_), Some(err)) => same("result", &json!("files"), err),
                    (Ok(done), None) => {
                        let got: Map<String, Value> = done.files.into_iter().collect();
                        same("files", &Value::Object(got), get(case, "files"));
                        same("warnings", &json!(done.warnings), get(case, "warnings"));
                        same("devices", &json!(done.devices), get(case, "devices"));
                        same(
                            "activities",
                            &json!(done.activities),
                            get(case, "activities"),
                        );
                    }
                }
            }
            Some("maps") => {
                let stock: Value =
                    serde_json::from_str(get(case, "map_list").as_str().unwrap_or("{}")).unwrap();
                let mut warnings = Vec::new();
                let maps = stock_remote_maps(
                    &stock,
                    get(case, "devices"),
                    &string_map(get(case, "dev_map")),
                    &string_map(get(case, "act_map")),
                    &mut warnings,
                );
                same("maps", &json!(maps), get(case, "maps"));
                same("warnings", &json!(warnings), get(case, "warnings"));
            }
            Some("default_map") => {
                let only: Option<Vec<String>> = get(case, "only")
                    .as_array()
                    .map(|o| o.iter().map(py_str).collect());
                let map = default_remote_map(
                    get(case, "activities"),
                    get(case, "devices"),
                    get(case, "remote").as_str().unwrap_or(""),
                    &roles_of(get(case, "roles")),
                    only.as_deref(),
                );
                same("map", &map, get(case, "map"));
            }
            other => bad.push(format!("{name}: unknown kind {other:?}")),
        }
        bad
    }

    fn check_all(cases: &[Value]) {
        let bad: Vec<String> = cases.iter().flat_map(check).collect();
        assert!(
            bad.is_empty(),
            "{} of {} cases differ:\n{}",
            bad.len(),
            cases.len(),
            bad.join("\n")
        );
    }

    #[test]
    fn the_python_tools_imports() {
        let cases: Vec<Value> = serde_json::from_str(CASES).unwrap();
        assert!(cases.len() >= 16, "{} cases", cases.len());
        check_all(&cases);
    }

    /// Real setups, recorded with `stock_setup_cases.py --private <backup.tar>` into a file kept
    /// off the repository: `HNG_STOCK_CASES=<file> cargo test -- --ignored`.
    #[test]
    #[ignore]
    fn real_setups() {
        let path = std::env::var("HNG_STOCK_CASES").expect("HNG_STOCK_CASES");
        let cases: Vec<Value> =
            serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap();
        check_all(&cases);
    }

    #[test]
    fn playstation_keys() {
        let key = |mask: &str, code: &str| {
            format!(
                "G:PlayStationBT 26 Bit:(0xa101{mask}{code}ffffffffff0105)()\
                 (0xa101000000ffffffffffff0005):3"
            )
        };
        assert_eq!(
            playstation_key(&key("001000", "5c")).as_deref(),
            Some("PS3:5C")
        );
        assert_eq!(
            playstation_key(&key("000000", "00")).as_deref(),
            Some("PS3:00")
        );
        assert_eq!(
            playstation_key(&key("000000", "75")).as_deref(),
            Some("PS3:75")
        );
        // a key the Hub does not send, a held key, another protocol
        assert_eq!(playstation_key(&key("000000", "0a")), None);
        assert_eq!(
            playstation_key(
                "G:PlayStationBT 26 Bit:(0x000000000da10100000143ffffffffff010507d0000d\
                 a101000000ffffffffffff0005)()():3"
            ),
            None
        );
        assert_eq!(playstation_key("G:PlayStationBTX (0xa10100000043)"), None);
        assert_eq!(playstation_key("G:NEC:()(0x20DF10EF)():3"), None);
        assert_eq!(playstation_key("G:PlayStationBT (0xa1"), None);
    }

    #[test]
    fn hid_codes() {
        let code = |s: &str| convert_hid_code(&Value::from(s));
        assert_eq!(code("HID:07:0027"), "HID:07:0027");
        assert_eq!(code("G:HID(0x07, 0x0028)"), "HID:07:0028");
        assert_eq!(code("G:HID 16 Bit:()(07000027)():1"), "HID:07:0027");
        assert_eq!(code("G:HID 16 Bit:()(0c000041)():1"), "HID:0C:0041");
        assert_eq!(code("(070027)"), "HID:07:0027");
        assert_eq!(code("  plain  "), "plain");
        assert_eq!(convert_hid_code(&Value::Null), "");
    }

    #[test]
    fn map_identifiers() {
        let id = |s: &str| map_identifier(s);
        assert_eq!(
            id("16417Activity123"),
            Some(("16417".into(), "Activity", "123".into()))
        );
        assert_eq!(
            id("x12y16420Root"),
            Some(("16420".into(), "Root", String::new()))
        );
        assert_eq!(
            id("16421Activity-1"),
            Some(("16421".into(), "Activity", "-1".into()))
        );
        assert_eq!(id("Device55"), Some((String::new(), "Device", "55".into())));
        assert_eq!(id("Garbage"), None);
        assert_eq!(id("16417Activity"), None);
    }

    #[test]
    fn a_file_that_is_not_an_object_stops_it() {
        let files = StockFiles {
            device_list: "{}".into(),
            activity_list: Some("[]".into()),
            map_list: None,
        };
        let err = convert(&files).unwrap_err();
        assert_eq!(err.file, "ActivityList.json");
        let files = StockFiles {
            device_list: "{".into(),
            ..StockFiles::default()
        };
        assert_eq!(convert(&files).unwrap_err().file, "DeviceList.json");
    }

    #[test]
    fn pythons_numbers() {
        assert_eq!(int_or(&json!("500"), 1, false), 500);
        assert_eq!(int_or(&json!(" 2.9 "), 1, false), 2);
        assert_eq!(int_or(&json!("soon"), 7, false), 7);
        assert_eq!(int_or(&json!(0), 7, false), 7);
        assert_eq!(int_or(&json!(0), 7, true), 0);
        assert_eq!(int_or(&json!(true), 7, true), 7);
        assert_eq!(int_or(&json!(2.5), 7, false), 2);
        assert_eq!(digits_or_zero(&json!("250")), 250);
        assert_eq!(digits_or_zero(&json!(500.0)), 0);
        assert_eq!(digits_or_zero(&json!(-5)), 0);
        assert_eq!(py_str(&json!(5.0)), "5.0");
        assert_eq!(py_str(&json!(null)), "None");
    }
}
