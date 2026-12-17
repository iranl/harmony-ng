//! The second check of the redaction (`docs/APP_TOOLS_CONTRACTS.md`,
//! section 5.2): before a journal entry or an event is written, every value
//! that a secret of the run holds is replaced with `[redacted]` in its free
//! text: every string but the engine's own fields.
//!
//! The first check is at the source: secrets travel as [`Secret`], and
//! journal entries and events carry message keys and typed fields. This one
//! catches a secret that reached a string some other way, such as an error
//! message from the device that repeats the password.

use serde::Serialize;
use serde_json::Value;

use super::message::Message;
use crate::error::Error;
use crate::secret::{Secret, REDACTED};

/// The fields of a journal entry or an event that the engine writes itself,
/// at its top level, from its own ids, names and numbers: the journal's
/// reader depends on them, the app translates them, and a secret that
/// happens to equal part of a unit id or of `step_finished` must not change
/// them. `id` is the id of a prompt; the ids of its options are free text.
const ENGINE_FIELDS: [&str; 17] = [
    "run",
    "seq",
    "time",
    "type",
    "step",
    "flow",
    "flow_version",
    "tool",
    "mode",
    "steps",
    "result",
    "exit_code",
    "choice",
    "verified",
    "id",
    "kind",
    "unit",
];

/// The engine's fields inside `device`: the rest of it, such as a model
/// added later, is checked.
const DEVICE_FIELDS: [&str; 1] = ["unit_id"];

/// The fields of an error report that the engine writes itself: its
/// `message` and the fields added later are checked.
const ERROR_FIELDS: [&str; 3] = ["kind", "step", "exit_code"];

/// The fields that hold lists of messages the engine writes, such as
/// `changed`: each one keeps its key, a `&'static str` from the code that the
/// app translates. A record that is itself a message, such as a `status`,
/// keeps its key too. Any other object, a device's answer in a parameter or
/// in a step's `output`, is free text whatever its fields are named.
const MESSAGE_LISTS: [&str; 3] = ["changed", "intends", "options"];
const KEY: &str = "key";
const PARAMS: &str = "params";

/// The secrets of one run, and the replacement of their values.
#[derive(Default)]
pub(crate) struct Redactor {
    /// Each secret as it is and, when it differs, as JSON escapes it (a `"`,
    /// a `\` or a tab), the form it takes inside a message's text. Longest
    /// first, so a secret that contains another is replaced whole.
    forms: Vec<Secret<String>>,
}

impl Redactor {
    /// Adds a secret of the run.
    pub(crate) fn keep<T: AsRef<str>>(&mut self, secret: &Secret<T>) {
        let value = secret.expose().as_ref();
        // An empty value would match everywhere.
        if value.is_empty() {
            return;
        }
        let escaped = serde_json::to_string(value)
            .ok()
            .and_then(|quoted| Some(quoted.strip_prefix('"')?.strip_suffix('"')?.to_owned()));
        for form in [Some(value.to_owned()), escaped].into_iter().flatten() {
            if !self.forms.iter().any(|kept| *kept.expose() == form) {
                self.forms.push(Secret::new(form));
            }
        }
        self.forms
            .sort_by_key(|kept| std::cmp::Reverse(kept.expose().len()));
    }

    /// Serializes a record and redacts its free text.
    pub(crate) fn to_value<T: Serialize>(&self, record: &T) -> Result<Value, Error> {
        let mut value = serde_json::to_value(record)?;
        self.redact_record(&mut value);
        Ok(value)
    }

    /// Redacts a message's parameters, before it is rendered as text: in a
    /// text, a secret inside a parameter that is itself JSON, such as a
    /// device's answer, is escaped twice and no longer matches.
    pub(crate) fn message(&self, message: Message) -> Message {
        message.map_params(|value| self.redact_all(value))
    }

    /// Replaces every secret of the run in a text.
    pub(crate) fn text(&self, text: &str) -> String {
        self.forms.iter().fold(text.to_owned(), |text, secret| {
            text.replace(secret.expose().as_str(), REDACTED)
        })
    }

    /// Redacts a journal entry or an event: every string but the engine's
    /// own fields, which are known by where they are, not by name alone. A
    /// message flattened into the record, such as a `status`, keeps its key.
    fn redact_record(&self, value: &mut Value) {
        let Value::Object(fields) = value else {
            return self.redact_all(value);
        };
        let message = fields.contains_key(PARAMS);
        for (name, field) in fields.iter_mut() {
            match name.as_str() {
                "device" => self.redact_object(field, &DEVICE_FIELDS),
                "error" => self.redact_object(field, &ERROR_FIELDS),
                KEY if message => {}
                name if MESSAGE_LISTS.contains(&name) => self.redact_messages(field),
                name if ENGINE_FIELDS.contains(&name) => {}
                _ => self.redact_all(field),
            }
        }
    }

    /// Redacts an object but its engine fields.
    fn redact_object(&self, value: &mut Value, engine_fields: &[&str]) {
        let Value::Object(fields) = value else {
            return self.redact_all(value);
        };
        for (name, field) in fields.iter_mut() {
            if !engine_fields.contains(&name.as_str()) {
                self.redact_all(field);
            }
        }
    }

    /// Redacts a list of messages but their keys.
    fn redact_messages(&self, value: &mut Value) {
        let Value::Array(messages) = value else {
            return self.redact_all(value);
        };
        for message in messages {
            self.redact_object(message, &[KEY]);
        }
    }

    fn redact_all(&self, value: &mut Value) {
        match value {
            Value::String(text) => *text = self.text(text),
            Value::Array(items) => items.iter_mut().for_each(|item| self.redact_all(item)),
            Value::Object(fields) => fields.values_mut().for_each(|field| self.redact_all(field)),
            Value::Null | Value::Bool(_) | Value::Number(_) => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::*;

    fn redactor(secrets: &[&str]) -> Redactor {
        let mut redactor = Redactor::default();
        for secret in secrets {
            redactor.keep(&Secret::new(*secret));
        }
        redactor
    }

    #[test]
    fn free_text_is_checked_at_any_depth() {
        let redactor = redactor(&["hunter22"]);
        let record = json!({
            "type": "step_failed",
            "params": {"step": "hunter22", "result": ["x", "hunter22"], "reply": {"key": "hunter22", "params": {}}},
            "changed": [{"key": "wifi.set", "params": {
                "password": "hunter22",
                "reply": {"key": "hunter22", "params": {"ssid": "hunter22"}},
            }}],
            "device": {"unit_id": "unit-1", "model": "hunter22"},
            "error": {"kind": "io", "message": "refused hunter22", "check": "hunter22"},
            "options": [{"id": "hunter22", "key": "wifi.network"}],
            "output": {
                "result": "hunter22",
                "device": {"unit_id": "hunter22"},
                "key": "hunter22",
                "params": {},
            },
            "added_later": "hunter22",
        });

        assert_eq!(
            redactor.to_value(&record).expect("record serializes"),
            json!({
                "type": "step_failed",
                "params": {"step": "[redacted]", "result": ["x", "[redacted]"], "reply": {"key": "[redacted]", "params": {}}},
                "changed": [{"key": "wifi.set", "params": {
                    "password": "[redacted]",
                    "reply": {"key": "[redacted]", "params": {"ssid": "[redacted]"}},
                }}],
                "device": {"unit_id": "unit-1", "model": "[redacted]"},
                "error": {"kind": "io", "message": "refused [redacted]", "check": "[redacted]"},
                "options": [{"id": "[redacted]", "key": "wifi.network"}],
                "output": {
                    "result": "[redacted]",
                    "device": {"unit_id": "[redacted]"},
                    "key": "[redacted]",
                    "params": {},
                },
                "added_later": "[redacted]",
            })
        );
        // A record that is not a message keeps no `key`.
        assert_eq!(
            redactor
                .to_value(&json!({"type": "added_later", "key": "hunter22"}))
                .expect("record serializes"),
            json!({"type": "added_later", "key": "[redacted]"})
        );
    }

    #[test]
    fn the_engine_s_own_fields_are_left_alone() {
        // A Wi-Fi password that is a date, inside the unit id and the run
        // id; one that is a word of the journal; one inside keys and ids.
        let redactor = redactor(&[
            "20990101",
            "finished",
            "normal",
            "password",
            "bytes",
            "confirm",
            "2099-01-01",
            "roll_back",
            "1.2.3",
        ]);
        let records = [
            json!({
                "run": "20990101T000000Z-0001",
                "time": "2099-01-01T00:00:00.000Z",
                "type": "step_finished",
                "mode": "normal",
                "device": {"unit_id": "20990101000000-000123"},
                "changed": [{"key": "wifi.password_set", "params": {}}],
                "intends": [{"key": "wifi.password_send", "params": {}}],
            }),
            json!({
                "type": "prompt",
                "id": "wifi_password_keep",
                "step": "wifi_password",
                "kind": "confirm",
                "key": "wifi.keep_password",
                "params": {},
                "options": [{"id": "keep", "key": "wifi.password_keep", "params": {}}],
            }),
            json!({"type": "progress", "unit": "bytes"}),
            json!({"type": "run_resumed", "choice": "roll_back", "tool": {"version": "1.2.3"}}),
            json!({"type": "step_failed", "error": {"kind": "password", "step": "password"}}),
        ];

        for record in records {
            assert_eq!(
                redactor.to_value(&record).expect("record serializes"),
                record
            );
        }
    }

    #[test]
    fn a_secret_is_also_found_as_json_escapes_it() {
        let redactor = redactor(&["pa\"ss\\word\t9"]);
        let text = serde_json::to_string("pa\"ss\\word\t9").expect("text serializes");

        assert_eq!(
            redactor.text(&format!("stored={text}")),
            "stored=\"[redacted]\""
        );
        assert_eq!(redactor.text("pa\"ss\\word\t9"), "[redacted]");
    }

    #[test]
    fn a_secret_that_contains_another_is_replaced_whole() {
        let redactor = redactor(&["pass", "password123"]);

        assert_eq!(
            redactor.text("password123 and pass"),
            "[redacted] and [redacted]"
        );
    }

    #[test]
    fn an_empty_secret_is_ignored() {
        let redactor = redactor(&[""]);

        assert_eq!(redactor.text("nothing to hide"), "nothing to hide");
    }
}
