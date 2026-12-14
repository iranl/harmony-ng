pub(super) fn bridge_ready(plugins: &[Value]) -> bool {
    let mut bridge = plugins.iter().filter(|p| p["id"] == MATTER);
    bridge
        .next()
        .is_some_and(|p| p["enabled"] == true && p["running"] == true && p["compatible"] != false)
        && bridge.next().is_none()
}

pub fn matter_device(raw: &Value) -> bool {
    raw["plugin"] == MATTER || (raw["plugin"].is_null() && raw["type"] == "plugin:harmony-matter")
}
fn button_id(name: &str) -> Option<u8> {
    let n = name.strip_prefix("Button")?.parse::<u8>().ok()?;
    ((1..=7).contains(&n) && name == format!("Button{n}")).then_some(n)
}
pub fn targets(h: &Hub) -> Vec<(String, Command)> {
    let mut out = vec![];
    for d in h.devices.iter().filter(|d| matter_device(&d.raw)) {
        for c in &d.commands {
            let Some(n) = button_id(&c.name) else {
                continue;
            };
            if !d.distinct(c) || c.body()["plugin"].as_str().is_some_and(|p| p != MATTER) {
                continue;
            }
            let row = d.raw["commands"]
                .as_array()
                .and_then(|rows| rows.iter().find(|v| v["name"] == c.name));
            if let Some(code) = row
                .and_then(|v| v["keyCode"].as_str())
                .filter(|code| !code.is_empty())
            {
                if code != format!("PLUGIN:{MATTER}:Button{n}") {
                    continue;
                }
            }
            let label = row
                .and_then(|r| r["label"].as_str())
                .filter(|s| !s.trim().is_empty() && s.len() <= 64 && !s.contains(char::is_control));
            let mut text = format!("Button {n}");
            if let Some(label) = label {
                text.push_str(" · ");
                text.push_str(label)
            }
            if d.name != "Matter buttons" {
                text = format!("{} · {text}", d.name)
            }
            out.push((text, c.clone()))
        }
    }
    out
}
