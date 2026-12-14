//! A step: one thing done to one device, small enough to check and to undo
//! (`docs/APP_TOOLS_CONTRACTS.md`, section 2.1).

use serde::Serialize;

use super::context::Context;
use super::message::Message;
use crate::error::Error;

/// One step of a flow, on the device handle `D` of that flow.
///
/// The engine calls the methods in this order: `observe`; when the step is
/// not done yet, `preconditions`, `run` and `verify`; when it is already
/// done, `verify` alone. A rollback calls `observe`, then `undo` when
/// `way_back` is automatic.
pub trait Step<D> {
    /// Stable `snake_case` name, unique in its flow, such as `stock_backup`.
    /// Journals and events use it.
    fn id(&self) -> &'static str;

    /// What the step changes.
    fn writes(&self) -> Writes;

    /// What the step is about to change, written to the journal before it
    /// runs: files, partitions and sizes, never their secret content.
    fn intends(&self) -> Vec<Message>;

    /// Checks before anything happens. One that is not met returns
    /// [`Error::PreconditionFailed`] and stops the flow before the step.
    fn preconditions(&self, cx: &mut Context<'_, D>) -> Result<(), Error>;

    /// Reads the device's real state for this step. Used to skip a step whose
    /// effect is already there and to resume a run that did not finish.
    fn observe(&self, cx: &mut Context<'_, D>) -> Result<Observed, Error>;

    /// The action, with progress. Every write goes through
    /// [`Context::write`], so the dry run sees it. Returns what it changed.
    fn run(&self, cx: &mut Context<'_, D>) -> Result<Vec<Message>, Error>;

    /// Checks that the step worked. A check that fails returns
    /// [`Error::VerificationFailed`].
    fn verify(&self, cx: &mut Context<'_, D>) -> Result<(), Error>;

    /// How the step is undone.
    fn way_back(&self) -> WayBack;

    /// Undoes the step, for a step whose way back is [`WayBack::Automatic`]:
    /// restores what the run saved before it. The engine calls it for no
    /// other step, so the others keep this default.
    fn undo(&self, _cx: &mut Context<'_, D>) -> Result<(), Error> {
        Err(Error::NotImplemented {
            feature: format!("the automatic way back of step {}", self.id()),
        })
    }
}

/// What a step changes. The names are stable: journals and events use them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Writes {
    /// Only reads.
    Nothing,
    /// Files on this computer, such as a backup.
    Computer,
    /// Settings or files on the device.
    Device,
    /// Partitions, the kernel or the root image of the device.
    Flash,
}

impl Writes {
    /// Whether the step changes the device, and so needs a way back.
    pub(crate) fn changes_device(self) -> bool {
        matches!(self, Self::Device | Self::Flash)
    }
}

/// The device's real state for a step, as `observe` reads it.
#[derive(Debug, Clone, PartialEq)]
pub enum Observed {
    /// The step's effect is not there.
    NotDone,
    /// The step's effect is there.
    Done,
    /// The step cannot tell; the message says what it could not read. The
    /// engine never continues or rolls back such a step on a guess.
    Unknown(Message),
}

/// How a step is undone.
#[derive(Debug, Clone, PartialEq)]
pub enum WayBack {
    /// The step changes nothing on the device: there is nothing to undo.
    NotNeeded,
    /// [`Step::undo`] restores what the run saved before, such as the stock
    /// backup. Required for a step that writes to flash.
    Automatic,
    /// The user recovers by hand.
    Manual(Recovery),
}

/// A manual way back: a short recovery text and the guide it comes from.
#[derive(Debug, Clone, PartialEq)]
pub struct Recovery {
    /// The recovery text, as a message key.
    pub text: Message,
    /// The guide, such as `docs/FIRST_INSTALL_HUB.md#recovery`.
    pub guide: &'static str,
}
