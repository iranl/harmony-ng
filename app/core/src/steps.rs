//! Step engine: runs a flow, an ordered list of steps, on one device.
//!
//! The contract is `docs/APP_TOOLS_CONTRACTS.md`, sections 2 to 5. A step
//! declares what it writes, checks its preconditions, observes the device's
//! real state, runs, verifies and knows its way back. The engine keeps the
//! journal, resumes and rolls back, runs dry, stops at safe points, sends the
//! events and redacts every secret of the run. It knows nothing about USB,
//! SSH or a Hub: each flow brings its own device handle `D`, which its steps
//! use.
//!
//! The entry point is [`Runner`].

mod context;
mod event;
mod flow;
mod journal;
mod message;
mod prompt;
mod redact;
mod runner;
mod step;
mod utc;

#[cfg(test)]
mod tests;

pub use context::{Cancel, Context, Mode, UnitId};
pub use event::{EventSink, Unit};
pub use flow::{Flow, FlowError};
pub use journal::RunId;
pub use message::Message;
pub use prompt::{ActionAnswer, Prompt, PromptOption, Prompter};
pub use runner::{OpenRun, Resume, Runner};
pub use step::{Backup, Observed, Recovery, Step, WayBack, Writes};
