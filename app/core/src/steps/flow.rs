//! A flow: a named, versioned list of steps on one device
//! (`docs/APP_TOOLS_CONTRACTS.md`, section 2.5).

use std::collections::BTreeSet;

use thiserror::Error;

use super::event::StepInfo;
use super::step::{Backup, Step, WayBack, Writes};

/// A named, versioned list of steps, such as `hub_install`.
///
/// The version goes in the journal: a run that did not finish is resumed by
/// a later version of the flow only while the steps it lists still exist.
pub struct Flow<D> {
    name: &'static str,
    version: u32,
    steps: Vec<Box<dyn Step<D>>>,
}

/// A flow whose steps break a rule of section 2.1. Flows are written in the
/// code, so this is a bug that the flow's own test catches.
#[derive(Debug, Clone, PartialEq, Eq, Error)]
pub enum FlowError {
    /// Two steps have the same id: the journal could not tell them apart.
    #[error("step {0} appears twice in the flow")]
    DuplicateStep(&'static str),

    /// A step writes to the device and has no way back.
    #[error("step {0} writes to the device and has no way back")]
    NoWayBack(&'static str),

    /// A step writes to flash with a manual way back that it does not ask
    /// the user to accept.
    #[error("step {0} writes to flash without an automatic way back or the user's consent")]
    FlashWithoutAutomaticWayBack(&'static str),

    /// A step writes to flash with an automatic way back and names no backup.
    #[error("step {0} writes to flash and names no backup")]
    FlashWithoutBackup(&'static str),

    /// The backup a step names is not a step of the flow.
    #[error("step {step} needs backup {backup}, which is not a step of the flow")]
    UnknownBackup {
        step: &'static str,
        backup: &'static str,
    },

    /// The backup a step names comes after it.
    #[error("step {step} comes before its backup {backup}")]
    BackupAfterStep {
        step: &'static str,
        backup: &'static str,
    },
}

impl<D> Flow<D> {
    /// Builds a flow, checking the rules of section 2.1 on its steps.
    pub fn new(
        name: &'static str,
        version: u32,
        steps: Vec<Box<dyn Step<D>>>,
    ) -> Result<Self, FlowError> {
        let mut before = BTreeSet::new();
        for step in &steps {
            let id = step.id();
            if before.contains(id) {
                return Err(FlowError::DuplicateStep(id));
            }
            match (step.writes(), step.way_back(), step.backup()) {
                (Writes::Flash, WayBack::Automatic, None) => {
                    return Err(FlowError::FlashWithoutBackup(id));
                }
                (Writes::Flash, WayBack::Manual(_) | WayBack::NotNeeded, _) => {
                    return Err(FlowError::FlashWithoutAutomaticWayBack(id));
                }
                (Writes::Device, WayBack::NotNeeded, _) => return Err(FlowError::NoWayBack(id)),
                _ => {}
            }
            if let Some(Backup::Step(backup)) = step.backup() {
                if !before.contains(backup) {
                    let after = steps.iter().any(|later| later.id() == backup);
                    return Err(if after {
                        FlowError::BackupAfterStep { step: id, backup }
                    } else {
                        FlowError::UnknownBackup { step: id, backup }
                    });
                }
            }
            before.insert(id);
        }

        Ok(Self {
            name,
            version,
            steps,
        })
    }

    /// The flow's stable name, such as `hub_install`.
    pub fn name(&self) -> &'static str {
        self.name
    }

    /// The flow's version, raised when its steps change.
    pub fn version(&self) -> u32 {
        self.version
    }

    pub(crate) fn steps(&self) -> &[Box<dyn Step<D>>] {
        &self.steps
    }

    pub(crate) fn step(&self, id: &str) -> Option<&dyn Step<D>> {
        self.steps
            .iter()
            .map(|step| step.as_ref())
            .find(|step| step.id() == id)
    }

    /// Whether the flow runs beside a run that did not finish: every step
    /// writes nothing, as `hub_status`, only the host key records or only the
    /// udev rule (`Writes::runs_beside_open_run`).
    pub(crate) fn runs_beside_open_run(&self) -> bool {
        self.steps
            .iter()
            .all(|step| step.writes().runs_beside_open_run())
    }

    /// The step list of `run_started`.
    pub(crate) fn plan(&self) -> Vec<StepInfo> {
        self.steps
            .iter()
            .map(|step| StepInfo {
                id: step.id(),
                writes: step.writes(),
            })
            .collect()
    }
}
