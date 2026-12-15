//! A step: one thing done to one device, small enough to check and to undo
//! (`docs/APP_TOOLS_CONTRACTS.md`, section 2.1).

use serde::{Deserialize, Serialize};

use super::context::Context;
use super::message::Message;
use crate::error::Error;

/// One step of a flow, on the device handle `D` of that flow.
///
/// The engine calls the methods in this order: `observe`; when the step is
/// not done yet, `preconditions`, then the checks of `backup` and `way_back`,
/// `run` and `verify`; when it is already done, `verify` alone. A rollback
/// calls `observe`, then `undo` when `way_back` is automatic.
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

    /// The backup that must be finished and verified, in the same run,
    /// before the step runs (section 2.2, rule 1). Required for a step that
    /// writes to flash with an automatic way back; any other step may name
    /// one too.
    fn backup(&self) -> Option<Backup> {
        None
    }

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
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Writes {
    /// Only reads.
    Nothing,
    /// Files on this computer, such as a backup.
    Computer,
    /// Only the SSH host key records on this computer: the fingerprint
    /// confirmation step and the factory reset path's new key. It touches no
    /// file of a run, only the key record of the unit it checked, so such a
    /// step runs beside a run that did not finish.
    HostKeys,
    /// Only the Linux udev rule that lets this computer open the Hub: the
    /// step of `usb_access`. It touches no file of a run and only lets this
    /// computer reach the device, which a resume or a rollback over USB needs
    /// too, so such a step runs beside a run that did not finish.
    UsbRule,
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

    /// Whether a step that writes this lets its flow run beside an open run.
    /// A flow whose every step passes, mixing these values or not, runs
    /// there and is never an open run itself (section 2.4).
    pub(crate) fn runs_beside_open_run(self) -> bool {
        matches!(self, Self::Nothing | Self::HostKeys | Self::UsbRule)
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
    /// backup. A step that writes to flash needs it, or the user's consent.
    Automatic,
    /// The user recovers by hand.
    Manual(Recovery),
    /// The user recovers by hand, and accepts that before the step runs: the
    /// engine asks a `confirm` that names the recovery, and a no ends the run
    /// as cancelled. The only manual way back a step that writes to flash may
    /// have, for a step that cannot have a backup before it, such as the
    /// first access to a stock device (section 6.3, item 1).
    ManualWithConsent(Recovery),
}

impl WayBack {
    /// The recovery by hand, for a manual way back.
    pub(crate) fn recovery(&self) -> Option<Recovery> {
        match self {
            Self::Manual(recovery) | Self::ManualWithConsent(recovery) => Some(*recovery),
            Self::NotNeeded | Self::Automatic => None,
        }
    }
}

/// A manual way back: a short recovery text and the guide it comes from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Recovery {
    /// The recovery text, as a message key. A key alone, so it can go as a
    /// parameter of the engine's own messages.
    pub key: &'static str,
    /// The guide, such as `docs/FIRST_INSTALL_HUB.md#recovery`.
    pub guide: &'static str,
}

/// The backup a step needs before it runs.
///
/// A backup file of an earlier run of the same device (section 6.3, item 2)
/// comes with the typed files of section 6.2, item 5, which let the engine
/// find it in that run's journal and check it again on this computer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Backup {
    /// A step of the same flow, which must come before.
    Step(&'static str),
}
