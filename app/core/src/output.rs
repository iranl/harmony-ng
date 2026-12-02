//! Plain-text and JSON rendering for command results.
//!
//! Commands print plain text by default and a single JSON object with
//! `--json`. A result type implements [`Output`] once; the format decision
//! stays in the command-line tool.

use serde::Serialize;

/// The format used to render a result.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OutputFormat {
    /// Human-readable text, one or more lines.
    Text,
    /// One compact JSON object.
    Json,
}

/// A command result that can be printed as text or JSON.
pub trait Output: Serialize {
    /// Renders the value as plain text, without a trailing newline.
    fn render_text(&self) -> String;

    /// Renders the value as compact JSON, without a trailing newline.
    fn render_json(&self) -> Result<String, serde_json::Error> {
        serde_json::to_string(self)
    }

    /// Renders the value in the requested format.
    fn render(&self, format: OutputFormat) -> Result<String, serde_json::Error> {
        match format {
            OutputFormat::Text => Ok(self.render_text()),
            OutputFormat::Json => self.render_json(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(serde::Serialize)]
    struct Sample {
        name: String,
        count: u32,
    }

    impl Output for Sample {
        fn render_text(&self) -> String {
            format!("name: {}\ncount: {}", self.name, self.count)
        }
    }

    fn sample() -> Sample {
        Sample {
            name: "hub".to_owned(),
            count: 2,
        }
    }

    #[test]
    fn text_rendering_is_plain_lines() {
        assert_eq!(sample().render_text(), "name: hub\ncount: 2");
    }

    #[test]
    fn json_rendering_is_one_object() {
        assert_eq!(
            sample().render_json().expect("sample serializes"),
            r#"{"name":"hub","count":2}"#
        );
    }

    #[test]
    fn render_picks_the_requested_format() {
        assert_eq!(
            sample().render(OutputFormat::Text).expect("text renders"),
            "name: hub\ncount: 2"
        );
        assert_eq!(
            sample().render(OutputFormat::Json).expect("JSON renders"),
            r#"{"name":"hub","count":2}"#
        );
    }
}
