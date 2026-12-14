//! A flow: a named, versioned list of steps on one device
//! (`docs/APP_TOOLS_CONTRACTS.md`, section 2.5).

use std::collections::BTreeSet;

use thiserror::Error;

use super::event::StepInfo;
use super::step::{Step, WayBack, Writes};

/// A named, versioned list of steps, such as `hub_install`.
///
/// The version goes in the journal: a run that did not finish is resumed by
/// a later version of the flow only while the steps it lists still exist.
pub struct Flow<D> {
    name: &'static str,
    version: u32,
    backup: Option<&'static str>,
    steps: Vec<Box<dyn Step<D>>>,
}

/// A flow whose steps break a rule of section 2.1. Flows are written in the
/// code, so this is a bug that the flow's own test catches.
#[derive(Debug, Clone, PartialEq, Eq, Error)]
pub enum FlowError {
    /// Two steps have the same id: the journal could not tell them apart.
    #[error("step {0} appears twice in the flow")]
    DuplicateStep(&'static str),

    /// The backup step named by the flow is not one of its steps.
    #[error("backup step {0} is not a step of the flow")]
    UnknownBackup(&'static str),

    /// A step writes to the device and has no way back.
    #[error("step {0} writes to the device and has no way back")]
    NoWayBack(&'static str),

    /// A step writes to flash and its way back is not automatic.
    #[error("step {0} writes to flash without an automatic way back")]
    FlashWithoutAutomaticWayBack(&'static str),

    /// A step writes to flash before the flow's backup step, or the flow has
    /// none.
    #[error("step {0} writes to flash before the flow's backup step")]
    FlashBeforeBackup(&'static str),
}

impl<D> Flow<D> {
    /// Builds a flow. `backup` names the step that the engine requires to be
    /// finished and verified, in the same run, before any step that writes to
    /// flash.
    pub fn new(
        name: &'static str,
        version: u32,
        backup: Option<&'static str>,
        steps: Vec<Box<dyn Step<D>>>,
    ) -> Result<Self, FlowError> {
        if let Some(backup) = backup {
            if !steps.iter().any(|step| step.id() == backup) {
                return Err(FlowError::UnknownBackup(backup));
            }
        }

        let mut ids = BTreeSet::new();
        let mut backed_up = false;
        for step in &steps {
            let id = step.id();
            if !ids.insert(id) {
                return Err(FlowError::DuplicateStep(id));
            }
            let way_back = step.way_back();
            match step.writes() {
                Writes::Flash if way_back != WayBack::Automatic => {
                    return Err(FlowError::FlashWithoutAutomaticWayBack(id));
                }
                Writes::Flash if !backed_up => return Err(FlowError::FlashBeforeBackup(id)),
                Writes::Device if way_back == WayBack::NotNeeded => {
                    return Err(FlowError::NoWayBack(id));
                }
                _ => {}
            }
            backed_up |= backup == Some(id);
        }

        Ok(Self {
            name,
            version,
            backup,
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

    pub(crate) fn backup(&self) -> Option<&'static str> {
        self.backup
    }

    pub(crate) fn steps(&self) -> &[Box<dyn Step<D>>] {
        &self.steps
    }

    pub(crate) fn contains(&self, id: &str) -> bool {
        self.steps.iter().any(|step| step.id() == id)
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
