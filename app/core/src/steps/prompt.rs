//! Prompts: how a step asks the user (`docs/APP_TOOLS_CONTRACTS.md`,
//! section 2.6).
//!
//! A step never reads the terminal itself: it asks through
//! [`Context`](super::Context), which sends the `prompt` event and hands the
//! question to the [`Prompter`]. The app shows a prompt as a screen of the
//! wizard; the CLI asks on the terminal or takes the answer from a flag.

use serde::Serialize;

use super::message::Message;
use crate::error::Error;
use crate::secret::Secret;

/// A question to the user.
#[derive(Debug, Clone, PartialEq)]
pub struct Prompt {
    /// Stable id of the prompt in its step, such as `wifi_password`. The CLI
    /// maps it to the flag that answers it.
    pub id: &'static str,
    /// The step that asks.
    pub step: &'static str,
    /// The question, as a message key.
    pub message: Message,
    /// The options of a `choice` prompt, empty for the other kinds.
    pub options: Vec<PromptOption>,
}

/// One option of a `choice` prompt, such as a Wi-Fi network.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct PromptOption {
    /// The id the answer names.
    pub id: String,
    /// What the user sees, as a message key.
    #[serde(flatten)]
    pub label: Message,
}

/// The answer to an `action` prompt, such as "Plug the Hub into this
/// computer".
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ActionAnswer {
    /// The user did it.
    Done,
    /// The user gave up: the run stops at this safe point, as interrupted.
    Cancel,
}

/// Answers the prompts of a run: the wizard in the app, the terminal or the
/// flags in the CLI.
///
/// Without a terminal and without the flag that answers a prompt, the CLI's
/// prompter returns [`Error::InvalidArguments`] naming that flag.
pub trait Prompter {
    /// A `confirm` prompt: yes or no.
    fn confirm(&mut self, prompt: &Prompt) -> Result<bool, Error>;
    /// A `choice` prompt: the id of one of `prompt.options`.
    fn choose(&mut self, prompt: &Prompt) -> Result<String, Error>;
    /// A `text` prompt.
    fn text(&mut self, prompt: &Prompt) -> Result<String, Error>;
    /// A `secret` prompt: the text stays in memory only, inside a
    /// [`Secret`].
    fn secret(&mut self, prompt: &Prompt) -> Result<Secret<String>, Error>;
    /// An `action` prompt: done, or cancel.
    fn action(&mut self, prompt: &Prompt) -> Result<ActionAnswer, Error>;
}

/// The kind of a prompt, as the `prompt` event names it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum PromptKind {
    Confirm,
    Choice,
    Text,
    Secret,
    Action,
}
