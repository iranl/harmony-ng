//! Self-contained, in-memory example. No transports, event readers or files.
use crate::{
    edit::{Draft, Kind},
    model::{id, Hub},
};
use serde_json::{json, Value};

pub use hng_desktop::demo_home::home;
pub fn matter_buttons() -> crate::model::Device {
    crate::model::Device::from_row(json!({
        "id":"demo-matter","plugin":"harmony-matter","name":"Matter buttons","hideOnRemote":true,
        "commands":[{"name":"Button1","label":"Reading lights"},{"name":"Button2","label":"Curtains"}]
    })).unwrap()
}

pub fn save(hub: &mut Hub, draft: &Draft) -> Result<(), &'static str> {
    let mut devices: Vec<_> = hub.devices.iter().map(|d| d.raw.clone()).collect();
    let mut activities: Vec<_> = hub.activities.iter().map(|a| a.raw.clone()).collect();
    let rows = if draft.kind == Kind::Activity {
        &mut activities
    } else {
        &mut devices
    };
    let Some(mut body) = draft.validate(&json!(&*rows))? else {
        return Ok(());
    };
    if draft.original.is_none() {
        body["id"] = json!((rows.len() + 1).to_string());
        rows.push(body);
    } else if let Some(row) = rows
        .iter_mut()
        .find(|row| id(&row["id"]) == id(&draft.value["id"]))
    {
        let fields = body.as_object_mut().unwrap();
        fields.remove("deviceId");
        row.as_object_mut().unwrap().append(fields);
    }
    let updated = Hub::from_json(
        json!({"hub_name":hub.name}),
        Value::Array(activities),
        Value::Array(devices),
        json!({"state":0,"activity":"-1"}),
    )
    .ok_or("Cannot update this preview.")?;
    hub.activities = updated.activities;
    hub.devices = updated.devices;
    Ok(())
}
