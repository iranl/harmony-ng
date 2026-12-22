//! Version information for the workspace.
//!
//! [`VERSION`] comes from Cargo. [`GIT_DESCRIBE`] comes from the environment
//! variable set by `build.rs` when the crate is built inside this repository;
//! it is `"unknown"` when `git describe` is unavailable (packaged sources, a
//! missing tool, no tags, or a copy of `app/` inside another repository).

use serde::Serialize;

use crate::output::Output;

/// The version of the `hng-core` crate, from `Cargo.toml`.
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

/// The `git describe --tags --match=v* --always --abbrev=12` value recorded at build time.
pub const GIT_DESCRIBE: &str = match option_env!("HNG_GIT_DESCRIBE") {
    Some(value) => value,
    None => "unknown",
};

/// The version information printed by `hng version`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
pub struct VersionInfo {
    /// The crate version, such as `0.1.0`.
    pub version: &'static str,
    /// The `git describe` value, or `unknown`.
    pub git_describe: &'static str,
}

impl VersionInfo {
    /// Builds the version information for the crate that is running.
    pub fn current() -> Self {
        Self {
            version: VERSION,
            git_describe: GIT_DESCRIBE,
        }
    }
}

impl Output for VersionInfo {
    fn render_text(&self) -> String {
        let version = format!("version: {}", self.version);
        let describe = format!("git describe: {}", self.git_describe);
        format!("{version}\n{describe}")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn version_comes_from_cargo() {
        assert_eq!(VERSION, env!("CARGO_PKG_VERSION"));
        assert_eq!(VersionInfo::current().version, VERSION);
    }

    #[test]
    fn git_describe_is_never_empty() {
        assert!(!GIT_DESCRIBE.is_empty());
    }

    #[test]
    fn json_shape_is_stable() {
        let info = VersionInfo::current();
        let json = crate::output::Output::render_json(&info).expect("version serializes");
        let value: serde_json::Value = serde_json::from_str(&json).expect("version JSON parses");

        assert_eq!(value["version"], VERSION);
        assert_eq!(value["git_describe"], GIT_DESCRIBE);
    }
}
