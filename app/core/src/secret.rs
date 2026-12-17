//! Secrets: values that must never reach a log line, a journal, an event or a
//! report (`docs/APP_TOOLS_CONTRACTS.md`, section 5).

use std::fmt;

/// What a secret prints as, and what the redaction writes in its place.
pub const REDACTED: &str = "[redacted]";

/// A secret value: a Wi-Fi password, a private key, a token of the Hub's API,
/// the answer of a `secret` prompt.
///
/// `Debug` and `Display` print `[redacted]` and there is no `Serialize`, so a
/// secret cannot reach text or JSON by accident. Reading the value takes an
/// explicit [`Secret::expose`], which only the code that sends it to the
/// device calls.
pub struct Secret<T>(T);

impl<T> Secret<T> {
    /// Wraps a value from the moment it is read.
    pub fn new(value: T) -> Self {
        Self(value)
    }

    /// Returns the value itself, for the code that sends it to the device.
    pub fn expose(&self) -> &T {
        &self.0
    }
}

impl<T> fmt::Debug for Secret<T> {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(REDACTED)
    }
}

impl<T> fmt::Display for Secret<T> {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(REDACTED)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_secret_prints_redacted_and_exposes_its_value_on_request() {
        let secret = Secret::new("sentinel-wifi-6c1f".to_owned());

        assert_eq!(format!("{secret}"), "[redacted]");
        assert_eq!(format!("{secret:?}"), "[redacted]");
        assert_eq!(format!("{:?}", Some(&secret)), "Some([redacted])");
        assert_eq!(secret.expose(), "sentinel-wifi-6c1f");
    }
}
