use crate::model::Hub;
use serde_json::{json, Value};
pub fn home() -> Hub {
    let buttons="DirectionUp DirectionDown DirectionLeft DirectionRight Select Back Menu Home Info Guide Exit Play Pause Stop Rewind FastForward ChannelUp ChannelDown SkipForward SkipBack";
    let commands:Vec<_>=buttons.split_whitespace().chain("PowerOn PowerOff InputHDMI1 InputHDMI2 InputTV VolumeMute VolumeUp VolumeDown Red Green Yellow Blue".split_whitespace()).collect();
    let streaming:Vec<_>=buttons.split_whitespace().filter(|k|!k.starts_with("Channel"))
        .map(|key|json!({"name":key,"transport":"bt","id":format!("media_{key}"),"plugin":"player"})).collect();
    let devices = json!([
        {"id":"1","type":"Television","name":"Living Room TV","manufacturer":"LG","model":"OLED C4","controlPort":7,"commands":commands},
        {"id":"2","type":"Audio","name":"AV receiver","manufacturer":"Denon","model":"AVR-X2800H","controlPort":1,"commands":["Mute","VolumeUp","VolumeDown","PowerOn","PowerOff","InputTV","InputMedia","InputMusic","Direct","Surround"]},
        {"id":"3","type":"Streaming","name":"Apple TV","plugin":"apple-tv","config":{"host":"192.0.2.43","port":0},"manufacturer":"Apple","model":"TV 4K","commands":streaming},
        {"id":"4","type":"Console","name":"Game console","manufacturer":"Sony","model":"PlayStation 5","commands":["PowerOn","PowerOff","Home","Back","Select","Up","Down","Left","Right","Play","Pause"]}
    ]);
    let mut activities = Vec::new();
    for (i, (name, members, input)) in [
        ("Watch TV", vec!["1", "2"], "InputTV"),
        ("Movie night", vec!["1", "2", "3"], "InputHDMI1"),
        ("Play games", vec!["1", "2", "4"], "InputHDMI2"),
        ("Listen to music", vec!["2", "3"], "InputMusic"),
    ]
    .into_iter()
    .enumerate()
    {
        let mut start = Vec::new();
        let mut stop = Vec::new();
        for d in members.iter().filter(|&&s| s != "3") {
            start.push(json!({"type":"Command","command":"PowerOn","deviceId":d}));
            stop.push(json!({"type":"Command","command":"PowerOff","deviceId":d}));
        }
        start.push(json!({"type":"Delay","delay":1500}));
        start.push(json!({"type":"Command","deviceId":members[0],"command":input}));
        activities.push(
            json!({"name":name,"id":(i+1).to_string(),"order":i+1,"deviceIds":members,
            "startSequence":start,"stopSequence":stop}),
        );
    }
    let mut hub = Hub::from_json(
        json!({"hub_name":"Living Room","version":"4.0.2","role":"admin","mem_total_kb":61440}),
        Value::Array(activities),
        devices,
        json!({"state":2,"activity":"2"}),
    )
    .unwrap();
    hub.remotes.apply_rf_status(&json!({"running":true,"slots":[
        {"slot":1,"active":true,"model":"companion","model_name":"Harmony Companion","link":{"last_seen_s":5}},
        {"slot":2,"active":true,"model":"elite","model_name":"Harmony Elite","has_screen":true,"battery":{"percent":84},"link":{"last_seen_s":8}}
    ]}));
    hub.remotes.apply_bt_status(
        &json!({"running":true,"bd_remote":{"addr":"02:00:00:00:00:01","scoped_mapping":true}}),
    );
    hub
}
