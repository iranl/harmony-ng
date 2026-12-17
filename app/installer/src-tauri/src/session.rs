//! What a run remembers, whatever runs it: the prompts waiting for an answer and the last lines
//! of its log, for "Export log".

use std::collections::VecDeque;
use std::time::Instant;

use zeroize::Zeroizing;

use crate::contract::{Event, PromptEvent, Reply, ReplyError};

/// How many log lines a run keeps: enough for the debug lines of a whole install.
pub const LOG_LINES: usize = 5000;

#[derive(Debug)]
pub struct Session {
    started: Instant,
    pending: Vec<PromptEvent>,
    log: VecDeque<String>,
}

impl Default for Session {
    fn default() -> Self {
        Session {
            started: Instant::now(),
            pending: Vec::new(),
            log: VecDeque::new(),
        }
    }
}

impl Session {
    /// Records an event the installer sent, and remembers a prompt until it is answered.
    pub fn record_event(&mut self, event: &Event) {
        if let Event::Prompt(prompt) = event {
            self.pending.retain(|pending| pending.id != prompt.id);
            self.pending.push(prompt.clone());
        }
        // An event always serialises: its types hold only strings, numbers and enums.
        let line = serde_json::to_string(event).unwrap_or_default();
        self.push(format!("< {line}"));
    }

    /// Records a line of the installer's human-readable output (stderr), or one of the app's own.
    pub fn record_text(&mut self, line: &str) {
        self.push(format!("  {line}"));
    }

    /// Checks `reply` against the prompt it answers and returns the line to write on stdin, wiped
    /// once dropped. The log gets the reply without the value of a secret.
    pub fn take_reply(&mut self, reply: &Reply) -> Result<Zeroizing<String>, ReplyError> {
        let index = self
            .pending
            .iter()
            .position(|prompt| prompt.id == reply.id())
            .ok_or_else(|| ReplyError::NoSuchPrompt(reply.id().into()))?;
        let prompt = &self.pending[index];
        if !prompt.accepts(reply) {
            return Err(ReplyError::Mismatch(reply.id().into()));
        }
        let logged = serde_json::to_string(&prompt.loggable(reply)).unwrap_or_default();
        let wire = Zeroizing::new(serde_json::to_string(reply).unwrap_or_default());
        self.pending.remove(index);
        self.push(format!("> {logged}"));
        Ok(wire)
    }

    /// Cancels every prompt waiting for an answer and returns the lines to write on stdin.
    pub fn cancel_pending(&mut self) -> Vec<Zeroizing<String>> {
        let ids: Vec<String> = self
            .pending
            .iter()
            .map(|prompt| prompt.id.clone())
            .collect();
        ids.into_iter()
            .filter_map(|id| self.take_reply(&Reply::Cancel { id, cancel: true }).ok())
            .collect()
    }

    /// The kept log lines, oldest first, each with the seconds since the run started.
    pub fn log(&self) -> Vec<String> {
        self.log.iter().cloned().collect()
    }

    fn push(&mut self, line: String) {
        if self.log.len() == LOG_LINES {
            self.log.pop_front();
        }
        let elapsed = self.started.elapsed().as_secs_f64();
        self.log.push_back(format!("[{elapsed:9.3}] {line}"));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::contract::{parse_line, AnswerValue};

    fn secret_prompt() -> Event {
        parse_line(r#"{"v":1,"type":"prompt","id":"wifi_password","kind":"secret","label":"P"}"#)
            .unwrap()
    }

    fn answer(id: &str, value: &str) -> Reply {
        Reply::Answer {
            id: id.into(),
            value: AnswerValue::Text(value.into()),
        }
    }

    #[test]
    fn keeps_the_last_lines() {
        // A whole install's debug lines, as many as the window keeps.
        assert_eq!(LOG_LINES, 5000);
        let mut session = Session::default();
        for index in 0..LOG_LINES + 2 {
            session.record_text(&index.to_string());
        }
        let log = session.log();
        assert_eq!(log.len(), LOG_LINES);
        assert!(log[0].starts_with("[    0.0"), "{}", log[0]);
        assert!(log[0].ends_with("]   2"), "{}", log[0]);
        assert!(log[LOG_LINES - 1].ends_with(&format!("]   {}", LOG_LINES + 1)));
    }

    #[test]
    fn writes_a_secret_on_stdin_but_never_in_the_log() {
        let mut session = Session::default();
        session.record_event(&secret_prompt());
        let wire = session
            .take_reply(&answer("wifi_password", "hunter2"))
            .unwrap();
        assert_eq!(wire.as_str(), r#"{"id":"wifi_password","value":"hunter2"}"#);
        assert!(session.log().iter().all(|line| !line.contains("hunter2")));
        assert!(session.log().last().unwrap().contains("wifi_password"));
    }

    #[test]
    fn cancels_every_open_prompt_once() {
        let mut session = Session::default();
        session.record_event(&secret_prompt());
        let wires = session.cancel_pending();
        let wires: Vec<&str> = wires.iter().map(|wire| wire.as_str()).collect();
        assert_eq!(wires, [r#"{"id":"wifi_password","cancel":true}"#]);
        assert!(session.cancel_pending().is_empty());
    }

    #[test]
    fn answers_a_prompt_once() {
        let mut session = Session::default();
        session.record_event(&secret_prompt());
        assert!(session.take_reply(&answer("wifi_password", "a")).is_ok());
        assert_eq!(
            session.take_reply(&answer("wifi_password", "b")),
            Err(ReplyError::NoSuchPrompt("wifi_password".into()))
        );
    }

    #[test]
    fn checks_a_reply_against_the_latest_prompt_of_that_id() {
        let mut session = Session::default();
        session.record_event(
            &parse_line(r#"{"v":1,"type":"prompt","id":"p","kind":"confirm","label":"Go?"}"#)
                .unwrap(),
        );
        session.record_event(
            &parse_line(r#"{"v":1,"type":"prompt","id":"p","kind":"text","label":"Name"}"#)
                .unwrap(),
        );
        assert!(session.take_reply(&answer("p", "Hub")).is_ok());
        assert_eq!(
            session.take_reply(&answer("p", "again")),
            Err(ReplyError::NoSuchPrompt("p".into()))
        );
    }

    #[test]
    fn refuses_a_reply_that_does_not_fit() {
        let mut session = Session::default();
        session.record_event(
            &parse_line(r#"{"v":1,"type":"prompt","id":"ok","kind":"confirm","label":"Go?"}"#)
                .unwrap(),
        );
        assert_eq!(
            session.take_reply(&answer("ok", "yes")),
            Err(ReplyError::Mismatch("ok".into()))
        );
        // A refused reply leaves the prompt waiting.
        let yes = Reply::Answer {
            id: "ok".into(),
            value: AnswerValue::Bool(true),
        };
        assert!(session.take_reply(&yes).is_ok());
    }
}
