//! Transport-independent parts of the Hub's playback events (API 10.8, 10.13e, 10.14).
//! Activity and timer are siblings. Process both before publishing a snapshot.
use serde_json::Value;

#[derive(Debug, PartialEq, Eq, Clone)]
pub struct SleepTimer {
    pub activity: String,
    pub remaining_s: u64,
}

impl SleepTimer {
    pub fn parse(value: &Value) -> Option<Self> {
        if value["active"] != true {
            return None;
        }
        let activity = match &value["activity"] {
            Value::String(s) if !s.is_empty() && s != "-1" => s.clone(),
            Value::Number(n) => n.as_u64()?.to_string(),
            _ => return None,
        };
        let remaining_s = value["remainingS"].as_u64()?;
        (1..=14400).contains(&remaining_s).then_some(Self {
            activity,
            remaining_s,
        })
    }

    pub fn seconds_for(&self, running_id: Option<&str>) -> Option<u64> {
        (running_id == Some(&self.activity)).then_some(self.remaining_s)
    }
}

pub struct PlaybackFrame<'a> {
    pub activity: Option<&'a Value>,
    /// None means no timer update. A snapshot always replaces the prior timer,
    /// including when an older Hub omits it or reports null.
    pub timer: Option<&'a Value>,
}

impl<'a> PlaybackFrame<'a> {
    pub fn parse(frame: &'a Value) -> Self {
        let kind = frame["type"].as_str();
        let activity = match kind {
            Some("snapshot") => frame.get("activity_state"),
            Some("activity_state" | "pong") => Some(frame),
            _ => None,
        };
        let timer = match kind {
            Some("snapshot") => Some(&frame["sleep_timer"]),
            Some("sleep_timer") => Some(frame),
            _ => None,
        };
        Self { activity, timer }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn independent_snapshot_fields() {
        let snapshot: Value = serde_json::from_str(include_str!(
            "../../../tests/fixtures/activity-reconnect.json"
        ))
        .unwrap();
        let frame = PlaybackFrame::parse(&snapshot);
        assert_eq!(frame.activity.unwrap()["activity"], "3");
        let timer = frame.timer.and_then(SleepTimer::parse).unwrap();
        assert_eq!(timer.seconds_for(Some("3")), Some(895));
        assert_eq!(timer.seconds_for(Some("4")), None);
        assert!(PlaybackFrame::parse(&json!({"type":"activity_state"}))
            .timer
            .is_none());
        let old = json!({"type":"snapshot","activity_state":{"activity":"3","state":2}});
        let frame = PlaybackFrame::parse(&old);
        assert!(frame.activity.is_some());
        assert_eq!(frame.timer, Some(&Value::Null));
    }

    #[test]
    fn timer_events_do_not_imply_activity_changes() {
        let mut value = json!({"type":"sleep_timer","active":true,"activity":3,"remainingS":1});
        let frame = PlaybackFrame::parse(&value);
        assert!(frame.activity.is_none());
        assert_eq!(
            frame.timer.and_then(SleepTimer::parse).unwrap().activity,
            "3"
        );
        for bad in [json!(0), json!(-1), json!(14401), json!("25"), Value::Null] {
            value["remainingS"] = bad;
            assert_eq!(SleepTimer::parse(&value), None);
        }
        value["remainingS"] = json!(30);
        value["active"] = json!(false);
        assert_eq!(SleepTimer::parse(&value), None);
    }
}
