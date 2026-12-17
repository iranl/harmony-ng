//! SSH client, file transfer over `exec` channels and per-device host keys.
//!
//! The boundary of `docs/APP_TOOLS_CONTRACTS.md` section 1: the `hub` and
//! `remote` steps use this module to reach a rooted device; it runs no step
//! itself. Ported from the SSH parts of the Python tools and from
//! `tools/ssh_hostkeys.py` (`docs/APP_TOOLS_DESIGN.md`, section 6):
//!
//! - [`Session`]: connect with a time limit, log in with an Ed25519
//!   [`KeyPair`], run commands, upload and download files and save a
//!   command's output, with progress and a checksum check on the device
//!   ([`ChecksumAlgorithm`]); every call takes [`Limits`] (a time limit and a
//!   cancellation check).
//! - [`HostKeyStore`]: the host key of each device, recorded only by the
//!   steps that ask for it ([`NewHostKey`]) and checked on every connection.
//! - [`quote`]: puts a value into a device shell command as one word.
//!
//! The SSH library is `russh`, in pure Rust: the tool needs no `ssh` or `scp`
//! on the user's computer.

mod checksum;
mod host_keys;
mod key;
mod session;
mod shell;
mod transfer;

pub(crate) use checksum::Hasher;
pub use checksum::{Checksum, ChecksumAlgorithm};
pub use host_keys::HostKeyStore;
pub use key::KeyPair;
pub use session::{CommandOutput, Exit, Limits, NewHostKey, Session, Target};
pub use shell::quote;
pub use transfer::{Progress, Transferred};
