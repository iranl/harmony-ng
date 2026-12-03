//! Records the `git describe` value in `HNG_GIT_DESCRIBE` at build time.
//!
//! `HNG_GIT_DESCRIBE_OVERRIDE` takes precedence, so a packager can build
//! without git. When neither the override nor git is available the value is
//! `"unknown"`.

use std::path::{Path, PathBuf};
use std::process::Command;

/// Environment variable that overrides the `git describe` value.
const OVERRIDE_VAR: &str = "HNG_GIT_DESCRIBE_OVERRIDE";

fn main() {
    println!("cargo:rerun-if-env-changed={}", OVERRIDE_VAR);

    let describe = std::env::var(OVERRIDE_VAR)
        .ok()
        .map(|value| value.trim().to_owned())
        .filter(|value| !value.is_empty())
        .or_else(git_describe)
        .unwrap_or_else(|| "unknown".to_owned());

    println!("cargo:rustc-env=HNG_GIT_DESCRIBE={describe}");
}

fn git_describe() -> Option<String> {
    let git_dir = git_dir()?;
    watch_git_state(&git_dir);
    git_stdout(&["describe", "--tags", "--always", "--abbrev=12"])
}

/// Resolves the git directory through git, which also works from a worktree,
/// where `.git` is a file. Relative output is resolved against this crate's
/// directory, where Cargo runs the build script.
///
/// The repository is only trusted when its top level looks like this one: a
/// copy of `app/` inside another repository (a packager's tree) would
/// otherwise be stamped with that repository's tags. `VERSION` is checked too
/// because a copy placed under `app/` keeps the workspace marker at
/// `app/core/build.rs`.
fn git_dir() -> Option<PathBuf> {
    let root = PathBuf::from(git_stdout(&["rev-parse", "--show-toplevel"])?);
    let is_this_repository =
        root.join("VERSION").is_file() && root.join("app").join("core").join("build.rs").is_file();
    if !is_this_repository {
        return None;
    }

    let reported = git_stdout(&["rev-parse", "--git-dir"])?;
    absolute_path(&reported)
}

/// Resolves the directory that holds the shared refs. It differs from the git
/// directory in a linked worktree, where the commits and tags live in the main
/// checkout.
fn git_common_dir() -> Option<PathBuf> {
    let reported = git_stdout(&["rev-parse", "--git-common-dir"])?;
    absolute_path(&reported)
}

fn absolute_path(reported: &str) -> Option<PathBuf> {
    let path = PathBuf::from(reported);
    if path.is_absolute() {
        return Some(path);
    }

    let current = std::env::current_dir().ok()?;
    Some(current.join(path))
}

/// Asks Cargo to rerun the build script when the recorded state moves: a new
/// commit or tag (the refs and packed refs) or a checkout (HEAD). The common
/// directory is watched too, because a linked worktree keeps its refs there.
///
/// The whole refs directory is watched rather than just the current branch, so
/// a ref file that only appears with the first commit or a new tag is caught.
fn watch_git_state(git_dir: &Path) {
    watch(&git_dir.join("HEAD"));
    watch_refs(git_dir);

    if let Some(common_dir) = git_common_dir() {
        watch_refs(&common_dir);
    }
}

fn watch_refs(git_dir: &Path) {
    watch(&git_dir.join("refs"));
    watch(&git_dir.join("packed-refs"));
}

/// Emits `cargo:rerun-if-changed` for an existing path only: Cargo reruns the
/// build script on every build when a watched path is missing.
fn watch(path: &Path) {
    if path.exists() {
        println!("cargo:rerun-if-changed={}", path.display());
    }
}

fn git_stdout(args: &[&str]) -> Option<String> {
    let output = Command::new("git").args(args).output().ok()?;
    if !output.status.success() {
        return None;
    }

    let stdout = String::from_utf8(output.stdout).ok()?;
    let text = stdout.trim();

    if text.is_empty() {
        None
    } else {
        Some(text.to_owned())
    }
}
