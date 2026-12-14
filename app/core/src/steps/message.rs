//! Message keys and parameters: the only text that events, journal entries
//! and step errors carry (`docs/APP_TOOLS_CONTRACTS.md`, sections 3.1 and 5.1).

use std::collections::BTreeMap;
use std::fmt;

use serde::Serialize;
use serde_json::Value;

/// A message key with its parameters, such as `backup.copying_partition`
/// with `{"name": "mtd4"}`.
///
/// The app translates the key into its languages and the CLI renders it in
/// English, so events carry no sentences. The key is a `&'static str`: a
/// step cannot build one with `format!` and slip a value, a secret for
/// example, into the text. Values go into the parameters, which the
/// redaction checks.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Message {
    key: &'static str,
    params: BTreeMap<&'static str, Value>,
}

impl Message {
    /// A message without parameters.
    pub fn new(key: &'static str) -> Self {
        Self {
            key,
            params: BTreeMap::new(),
        }
    }

    /// Adds a parameter, such as `.with("name", "mtd4")`.
    pub fn with(mut self, name: &'static str, value: impl Into<Value>) -> Self {
        self.params.insert(name, value.into());
        self
    }

    /// Changes each parameter's value in place: the redaction of section 5.2.
    pub(crate) fn map_params(mut self, change: impl Fn(&mut Value)) -> Self {
        self.params.values_mut().for_each(change);
        self
    }
}

/// The key followed by the parameters as JSON, such as
/// `backup.copying_partition (name="mtd4")`: the text of the step errors
/// until the English table of section 3.1 has keys to render.
impl fmt::Display for Message {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(self.key)?;
        if self.params.is_empty() {
            return Ok(());
        }
        let params: Vec<String> = self
            .params
            .iter()
            .map(|(name, value)| format!("{name}={value}"))
            .collect();
        write!(formatter, " ({})", params.join(", "))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_message_serializes_as_key_and_params() {
        let message = Message::new("backup.copying_partition")
            .with("name", "mtd4")
            .with("size", 8_388_608);

        assert_eq!(
            serde_json::to_string(&message).expect("message serializes"),
            r#"{"key":"backup.copying_partition","params":{"name":"mtd4","size":8388608}}"#
        );
    }

    #[test]
    fn a_message_without_params_keeps_an_empty_object() {
        assert_eq!(
            serde_json::to_string(&Message::new("hub.wifi_down")).expect("message serializes"),
            r#"{"key":"hub.wifi_down","params":{}}"#
        );
    }

    #[test]
    fn the_text_form_is_the_key_and_the_params() {
        let message = Message::new("backup.copying_partition")
            .with("name", "mtd4")
            .with("size", 8);

        assert_eq!(
            message.to_string(),
            r#"backup.copying_partition (name="mtd4", size=8)"#
        );
        assert_eq!(Message::new("hub.wifi_down").to_string(), "hub.wifi_down");
    }
}
