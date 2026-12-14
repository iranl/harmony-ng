//! The second check of the redaction (`docs/APP_TOOLS_CONTRACTS.md`,
//! section 5.2): before a journal entry or an event is written, every value
//! that a secret of the run holds is replaced with `[redacted]`.
//!
//! The first check is at the source: secrets travel as [`Secret`], and
//! journal entries and events carry message keys and typed fields. This one
//! catches a secret that reached a string some other way, such as an error
//! message from the device that repeats the password.

use serde::Serialize;
use serde_json::Value;

use crate::error::Error;
use crate::secret::{Secret, REDACTED};

/// The secrets of one run, and the replacement of their values.
#[derive(Default)]
pub(crate) struct Redactor {
    /// Longest first, so a secret that contains another is replaced whole.
    secrets: Vec<Secret<String>>,
}

impl Redactor {
    /// Adds a secret of the run.
    pub(crate) fn keep<T: AsRef<str>>(&mut self, secret: &Secret<T>) {
        let value = secret.expose().as_ref();
        // An empty value would match everywhere.
        if value.is_empty() || self.secrets.iter().any(|kept| kept.expose() == value) {
            return;
        }
        self.secrets.push(Secret::new(value.to_owned()));
        self.secrets
            .sort_by_key(|kept| std::cmp::Reverse(kept.expose().len()));
    }

    /// Serializes a record and redacts every string in it.
    ///
    /// Object keys are left as they are: they are field and parameter names,
    /// `&'static str` from the code.
    pub(crate) fn to_value<T: Serialize>(&self, record: &T) -> Result<Value, Error> {
        let mut value = serde_json::to_value(record)?;
        self.redact(&mut value);
        Ok(value)
    }

    /// Replaces every secret of the run in a text.
    pub(crate) fn text(&self, text: &str) -> String {
        self.secrets.iter().fold(text.to_owned(), |text, secret| {
            text.replace(secret.expose().as_str(), REDACTED)
        })
    }

    fn redact(&self, value: &mut Value) {
        match value {
            Value::String(text) => *text = self.text(text),
            Value::Array(items) => items.iter_mut().for_each(|item| self.redact(item)),
            Value::Object(fields) => fields.values_mut().for_each(|field| self.redact(field)),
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
    fn every_string_is_checked_at_any_depth() {
        let redactor = redactor(&["hunter22"]);
        let record = json!({
            "type": "status",
            "params": {"echo": "the device said hunter22", "list": ["x", "hunter22"]},
            "size": 8,
        });

        assert_eq!(
            redactor.to_value(&record).expect("record serializes"),
            json!({
                "type": "status",
                "params": {"echo": "the device said [redacted]", "list": ["x", "[redacted]"]},
                "size": 8,
            })
        );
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
