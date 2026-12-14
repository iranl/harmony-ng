//! What a step sees of its run: the device, the writes, the events, the
//! prompts and the cancellation (`docs/APP_TOOLS_CONTRACTS.md`, section 2.2).

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use serde::{Deserialize, Serialize};

use super::event::{Event, EventSink, Stamped, Unit};
use super::journal::RunId;
use super::message::Message;
use super::prompt::{ActionAnswer, Prompt, PromptKind, PromptOption, Prompter};
use super::redact::Redactor;
use crate::error::Error;
use crate::secret::Secret;

/// How a run treats writes. The names are stable: journals and events use
/// them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Mode {
    /// Writes reach the device.
    Normal,
    /// Preconditions and reads run as usual and every write is replaced by a
    /// `would` event. The journal is kept for the report but never resumed.
    DryRun,
}

/// A device's own id: the Hub's or the remote's unit id, never the USB port
/// or the IP address, which change between runs. A run and its journal are
/// bound to one (section 2.2, rule 4).
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(transparent)]
pub struct UnitId(String);

impl UnitId {
    /// The unit id the device reports.
    pub fn new(id: impl Into<String>) -> Result<Self, Error> {
        let id = id.into();
        if id.is_empty() {
            return Err(Error::InvalidArguments {
                message: "a device's unit id cannot be empty".to_owned(),
            });
        }
        Ok(Self(id))
    }

    /// The unit id as text.
    pub fn as_str(&self) -> &str {
        &self.0
    }
}

/// A request to stop a run at its next safe point (section 2.2, rule 6).
/// Clones share the request: the Ctrl-C handler or the app's close button
/// keeps one, the run another.
#[derive(Debug, Clone, Default)]
pub struct Cancel(Arc<AtomicBool>);

impl Cancel {
    /// Asks the run to stop at its next safe point.
    pub fn cancel(&self) {
        self.0.store(true, Ordering::SeqCst);
    }

    /// Whether a stop was asked.
    pub fn is_cancelled(&self) -> bool {
        self.0.load(Ordering::SeqCst)
    }
}

/// The run as a step sees it.
///
/// Reads go to the device handle directly ([`Context::device`]); every write
/// goes through [`Context::write`], so a dry run can replace it.
pub struct Context<'c, D> {
    pub(super) device: &'c mut D,
    pub(super) unit_id: &'c UnitId,
    pub(super) mode: Mode,
    pub(super) cancel: &'c Cancel,
    pub(super) prompter: &'c mut dyn Prompter,
    pub(super) sink: &'c mut dyn EventSink,
    pub(super) redactor: &'c mut Redactor,
    pub(super) run: RunId,
    /// The sequence number of the next event, kept by the runner so it never
    /// repeats in one stream of events.
    pub(super) seq: &'c mut u64,
    /// The step that runs now, named by the events it sends.
    pub(super) step: &'static str,
    /// In a dry run, the writes the current step would have made.
    pub(super) would: Vec<Message>,
}

impl<D> Context<'_, D> {
    /// The device handle of the flow, for reads.
    pub fn device(&mut self) -> &mut D {
        &mut *self.device
    }

    /// The device's unit id.
    pub fn unit_id(&self) -> &UnitId {
        self.unit_id
    }

    /// Whether the run is a dry run.
    pub fn mode(&self) -> Mode {
        self.mode
    }

    /// A safe point: stops the run here, as interrupted, when a cancellation
    /// was asked. A step calls it between two writes, never in the middle of
    /// a flash write.
    pub fn checkpoint(&self) -> Result<(), Error> {
        if self.cancel.is_cancelled() {
            return Err(Error::Interrupted {
                reason: "cancelled".to_owned(),
            });
        }
        Ok(())
    }

    /// Makes one write to the device or to this computer. `what` describes
    /// it: in a dry run, the write is not made and `what` goes out as a
    /// `would` event instead.
    pub fn write(
        &mut self,
        what: Message,
        action: impl FnOnce(&mut D) -> Result<(), Error>,
    ) -> Result<(), Error> {
        match self.mode {
            Mode::Normal => action(&mut *self.device),
            Mode::DryRun => {
                self.emit(&Event::Would {
                    step: self.step,
                    message: &what,
                })?;
                self.would.push(what);
                Ok(())
            }
        }
    }

    /// Reports progress. `total` is `None` when it is not known.
    pub fn progress(&mut self, done: u64, total: Option<u64>, unit: Unit) -> Result<(), Error> {
        self.emit(&Event::Progress {
            step: self.step,
            done,
            total,
            unit,
        })
    }

    /// Says what the step is doing now.
    pub fn status(&mut self, message: Message) -> Result<(), Error> {
        self.emit(&Event::Status {
            step: self.step,
            message: &message,
        })
    }

    /// Asks a yes or no question.
    pub fn confirm(&mut self, id: &'static str, message: Message) -> Result<bool, Error> {
        self.ask(
            PromptKind::Confirm,
            id,
            message,
            Vec::new(),
            |prompter, prompt| prompter.confirm(prompt),
        )
    }

    /// Asks the user to pick one option; returns its id.
    pub fn choose(
        &mut self,
        id: &'static str,
        message: Message,
        options: Vec<PromptOption>,
    ) -> Result<String, Error> {
        self.ask(
            PromptKind::Choice,
            id,
            message,
            options,
            |prompter, prompt| {
                let answer = prompter.choose(prompt)?;
                if prompt.options.iter().any(|option| option.id == answer) {
                    Ok(answer)
                } else {
                    Err(Error::InvalidArguments {
                        message: format!("{answer:?} is not an option of prompt {}", prompt.id),
                    })
                }
            },
        )
    }

    /// Asks for a text, such as the Hub's name.
    pub fn text(&mut self, id: &'static str, message: Message) -> Result<String, Error> {
        self.ask(
            PromptKind::Text,
            id,
            message,
            Vec::new(),
            |prompter, prompt| prompter.text(prompt),
        )
    }

    /// Asks for a secret, such as the Wi-Fi password. The answer becomes a
    /// secret of the run: the redaction replaces it wherever it shows up.
    pub fn secret(&mut self, id: &'static str, message: Message) -> Result<Secret<String>, Error> {
        let secret = self.ask(
            PromptKind::Secret,
            id,
            message,
            Vec::new(),
            |prompter, prompt| prompter.secret(prompt),
        )?;
        self.redactor.keep(&secret);
        Ok(secret)
    }

    /// Asks the user to do something, such as plugging the Hub in. A cancel
    /// ends the run as cancelled (exit code 17).
    pub fn action(&mut self, id: &'static str, message: Message) -> Result<(), Error> {
        let answer = self.ask(
            PromptKind::Action,
            id,
            message,
            Vec::new(),
            |prompter, prompt| prompter.action(prompt),
        )?;
        match answer {
            ActionAnswer::Done => Ok(()),
            ActionAnswer::Cancel => Err(Error::Cancelled {
                reason: format!("the user cancelled prompt {id}"),
            }),
        }
    }

    /// Makes a secret read during the run, such as a key from a file or a
    /// token from the device, a secret of the run: the redaction replaces it
    /// wherever it shows up.
    pub fn keep_secret<T: AsRef<str>>(&mut self, secret: &Secret<T>) {
        self.redactor.keep(secret);
    }

    /// Starts the work of a step.
    pub(super) fn enter(&mut self, step: &'static str) {
        self.step = step;
        self.would.clear();
    }

    /// The writes the current step would have made, in a dry run.
    pub(super) fn take_would(&mut self) -> Vec<Message> {
        std::mem::take(&mut self.would)
    }

    /// Sends an event, stamped and redacted.
    pub(super) fn emit(&mut self, event: &Event<'_>) -> Result<(), Error> {
        let value = self.redactor.to_value(&Stamped {
            run: &self.run,
            seq: *self.seq,
            time: None,
            body: event,
        })?;
        *self.seq += 1;
        self.sink.emit(&value)
    }

    /// Sends the `prompt` event, asks the prompter, then sends
    /// `prompt_answered`, which never carries the answer.
    fn ask<T>(
        &mut self,
        kind: PromptKind,
        id: &'static str,
        message: Message,
        options: Vec<PromptOption>,
        answer: impl FnOnce(&mut dyn Prompter, &Prompt) -> Result<T, Error>,
    ) -> Result<T, Error> {
        let prompt = Prompt {
            id,
            step: self.step,
            message,
            options,
        };
        self.emit(&Event::Prompt {
            id,
            step: self.step,
            kind,
            message: &prompt.message,
            options: &prompt.options,
        })?;
        let answer = answer(&mut *self.prompter, &prompt)?;
        self.emit(&Event::PromptAnswered { id })?;
        Ok(answer)
    }
}
