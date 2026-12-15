//! Activity wire model and ordering shared with Android.
use serde::{Deserialize, Deserializer};
use serde_json::Value;

/// Ids are strings in the API, but older files may hold numbers.
pub(super) fn id<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    Ok(match Value::deserialize(d)? {
        Value::String(s) => s,
        Value::Number(n) => n.to_string(),
        _ => String::new(),
    })
}

pub(super) fn optional_id<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    Ok(match Value::deserialize(d)? {
        Value::String(s) => Some(s),
        Value::Number(n) => Some(n.to_string()),
        _ => None,
    })
}

pub(super) fn ids<'de, D: Deserializer<'de>>(d: D) -> Result<Vec<String>, D::Error> {
    Ok(match Value::deserialize(d)? {
        Value::Array(items) => items
            .into_iter()
            .filter_map(|v| match v {
                Value::String(s) => Some(s),
                Value::Number(n) => Some(n.to_string()),
                _ => None,
            })
            .collect(),
        _ => Vec::new(),
    })
}

#[derive(Clone, Debug, Deserialize)]
pub struct Activity {
    #[serde(deserialize_with = "id")]
    pub id: String,
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub order: Option<f64>,
    /// The icon picked in the activity editor (a name such as `tv` or `music`), if any.
    #[serde(default, rename = "icon")]
    pub icon: Option<String>,
    #[serde(default, rename = "deviceIds", deserialize_with = "ids")]
    pub device_ids: Vec<String>,
}

#[derive(Clone, Debug, Deserialize)]
pub struct ActivityList {
    #[serde(default)]
    pub activities: Vec<Activity>,
}

/// Display Order, lowest first; equal orders keep their place (docs/API.md 4.1).
pub fn sorted_activities(mut list: Vec<Activity>) -> Vec<Activity> {
    list.sort_by(|a, b| {
        a.order
            .unwrap_or(99.)
            .partial_cmp(&b.order.unwrap_or(99.))
            .unwrap_or(std::cmp::Ordering::Equal)
    });
    list
}
