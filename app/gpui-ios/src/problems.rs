//! Problems the app met (failed keys, lost links, refused calls), kept on the phone so they can be
//! copied for debugging later: each error message offers Copy, and the Account sheet copies a whole
//! report (app, system, Hub, the problems, and the end of the Hub's own log when this login may
//! read it). Nothing leaves the phone unless the user pastes it somewhere. No token or password
//! is ever written here: the Hub client keeps them out of its errors.

use std::collections::VecDeque;
use std::io::Write;
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::store;

/// How many problems are kept; older ones are dropped.
const KEEP: usize = 200;

#[derive(Clone, Debug, Serialize, Deserialize, PartialEq)]
pub struct Problem {
    /// Seconds since 1970 (UTC).
    pub at: u64,
    /// What the user saw ("Couldn't send Select: Can't reach the Hub").
    pub what: String,
    /// What a developer needs: the request and the underlying error.
    pub detail: String,
}

impl Problem {
    /// The problem as text to paste: time, message, and the detail indented below.
    pub fn text(&self) -> String {
        let mut out = format!("{}  {}", time(self.at), self.what);
        for line in self.detail.lines().filter(|l| !l.trim().is_empty()) {
            out.push_str("\n    ");
            out.push_str(line);
        }
        out
    }
}

#[derive(Default)]
pub struct Problems {
    list: VecDeque<Problem>,
    path: Option<PathBuf>,
}

impl Problems {
    /// The problems kept from earlier runs.
    pub fn load() -> Self {
        let path = store::data_dir().map(|d| d.join("problems.jsonl"));
        let list = path
            .as_ref()
            .and_then(|p| std::fs::read_to_string(p).ok())
            .map(|text| parse(&text))
            .unwrap_or_default();
        Problems { list, path }
    }

    pub fn len(&self) -> usize {
        self.list.len()
    }

    pub fn latest(&self) -> Option<&Problem> {
        self.list.back()
    }

    /// Keeps a problem, on disk too, and returns it.
    pub fn record(&mut self, what: impl Into<String>, detail: impl Into<String>) -> Problem {
        let problem = Problem {
            at: now(),
            what: what.into(),
            detail: detail.into(),
        };
        self.list.push_back(problem.clone());
        let trimmed = self.list.len() > KEEP;
        while self.list.len() > KEEP {
            self.list.pop_front();
        }
        if let Some(path) = &self.path {
            if let Some(dir) = path.parent() {
                let _ = std::fs::create_dir_all(dir);
            }
            if trimmed {
                let _ = std::fs::write(path, self.serialize());
            } else if let Ok(mut f) = std::fs::OpenOptions::new()
                .create(true)
                .append(true)
                .open(path)
                && let Ok(line) = serde_json::to_string(&problem)
            {
                let _ = writeln!(f, "{line}");
            }
        }
        problem
    }

    pub fn clear(&mut self) {
        self.list.clear();
        if let Some(path) = &self.path {
            let _ = std::fs::remove_file(path);
        }
    }

    /// The whole report: `context` lines first, then the problems newest first, then the Hub's log.
    pub fn report(&self, context: &[(&str, String)], hub_log: Option<&str>) -> String {
        let mut out = String::from("Harmony-NG app report\n");
        for (name, value) in context {
            out.push_str(&format!("{name}: {value}\n"));
        }
        out.push_str(&format!("Made: {}\n\n", time(now())));
        if self.list.is_empty() {
            out.push_str("No problems recorded.\n");
        } else {
            out.push_str(&format!("Problems ({}, newest first):\n", self.list.len()));
            for p in self.list.iter().rev() {
                out.push_str(&p.text());
                out.push('\n');
            }
        }
        if let Some(log) = hub_log.filter(|l| !l.trim().is_empty()) {
            out.push_str("\nEnd of the Hub's log:\n");
            out.push_str(log.trim_end());
            out.push('\n');
        }
        out
    }

    fn serialize(&self) -> String {
        self.list
            .iter()
            .filter_map(|p| serde_json::to_string(p).ok())
            .map(|l| l + "\n")
            .collect()
    }
}

fn parse(text: &str) -> VecDeque<Problem> {
    let mut list: VecDeque<Problem> = text
        .lines()
        .filter_map(|l| serde_json::from_str(l).ok())
        .collect();
    while list.len() > KEEP {
        list.pop_front();
    }
    list
}

fn now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// `2026-12-11 12:10:18 UTC`
fn time(at: u64) -> String {
    let (y, m, d) = store::civil_from_days((at / 86_400) as i64);
    let s = at % 86_400;
    format!(
        "{y:04}-{m:02}-{d:02} {:02}:{:02}:{:02} UTC",
        s / 3600,
        s / 60 % 60,
        s % 60
    )
}

/// The last `lines` lines of a log.
pub fn tail(log: &str, lines: usize) -> String {
    let all: Vec<&str> = log.lines().collect();
    all[all.len().saturating_sub(lines)..].join("\n")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_and_report() {
        let p = Problem {
            at: 1_797_012_618,
            what: "Couldn't send Select: Can't reach the Hub".into(),
            detail: "POST /api/ir-send device 5 Select tap\nUnreachable(\"refused\")".into(),
        };
        assert_eq!(
            p.text(),
            "2026-12-11 18:10:18 UTC  Couldn't send Select: Can't reach the Hub\n    \
             POST /api/ir-send device 5 Select tap\n    Unreachable(\"refused\")"
        );
        let mut problems = Problems::default();
        problems.list.push_back(p);
        let report = problems.report(&[("Hub", "http://h".into())], Some("a\nb\n"));
        assert!(report.contains("Hub: http://h\n"));
        assert!(report.contains("Problems (1, newest first):"));
        assert!(report.ends_with("End of the Hub's log:\na\nb\n"));
    }

    #[test]
    fn keeps_the_newest() {
        let text: String = (0..KEEP + 5)
            .map(|i| format!("{{\"at\":{i},\"what\":\"w\",\"detail\":\"\"}}\nnot json\n"))
            .collect();
        let list = parse(&text);
        assert_eq!(list.len(), KEEP);
        assert_eq!(list.front().map(|p| p.at), Some(5));
        assert_eq!(tail("1\n2\n3", 2), "2\n3");
    }
}
