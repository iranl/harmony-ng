//! Reset or disable Hub web UI authentication over SSH using `hub_user.sh`.
//!
//! Intended for owners who are locked out of a Hub (for example after setting an
//! unaccepted username or misplacing a password). Requires an authorized owner SSH
//! key on the Hub; secrets travel only inside the encrypted SSH stdin channel.

use std::fmt;
use std::time::Duration;

use serde::Serialize;
use thiserror::Error;
use zeroize::Zeroizing;

use crate::hub::account::{valid_username, MAX_PASSWORD_BYTES, MIN_PASSWORD_CHARS};
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

const TIMEOUT: Duration = Duration::from_secs(30);

/// What to change on the Hub over SSH.
#[derive(Clone, PartialEq, Eq)]
pub enum ResetAction {
    /// Disable Hub authentication while preserving existing account hashes (`hub_user.sh disable-auth`).
    DisableAuth,
    /// Create or reset an admin account and enable authentication (`hub_user.sh set-admin`).
    SetAdmin {
        username: String,
        password: Zeroizing<String>,
    },
}

impl ResetAction {
    pub fn set_admin(username: impl Into<String>, password: String) -> Self {
        Self::SetAdmin {
            username: username.into(),
            password: Zeroizing::new(password),
        }
    }
}

impl fmt::Debug for ResetAction {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::DisableAuth => f.write_str("DisableAuth"),
            Self::SetAdmin { username, .. } => f
                .debug_struct("SetAdmin")
                .field("username", username)
                .field("password", &"<redacted>")
                .finish(),
        }
    }
}

/// Outcome of a Hub auth reset over SSH.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct ResetReport {
    pub host: String,
    pub action: &'static str,
    pub username: Option<String>,
    pub output: String,
}

impl Output for ResetReport {
    fn render_text(&self) -> String {
        let summary = match (&self.username, self.action) {
            (_, "disable-auth") => format!("Sign-in turned off on {}.", self.host),
            (Some(user), _) => format!(
                "Admin account '{user}' updated on {} (sign-in is on).",
                self.host
            ),
            (None, _) => format!("Sign-in updated on {}.", self.host),
        };
        if self.output.is_empty() {
            summary
        } else {
            format!("{summary}\n{}", self.output)
        }
    }
}

/// Why an SSH auth reset did not succeed.
#[derive(Debug, Error)]
pub enum ResetAuthError {
    #[error("{0}")]
    InvalidInput(&'static str),

    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error("Hub auth reset failed: {0}")]
    RemoteFailed(String),
}

/// Validate a [`ResetAction`] locally before opening an SSH connection.
pub fn validate(action: &ResetAction) -> Result<(), ResetAuthError> {
    if let ResetAction::SetAdmin { username, password } = action {
        if !valid_username(username) {
            return Err(ResetAuthError::InvalidInput(
                "Usernames use 1 to 63 letters, digits, '.', '_', '@', '+' or '-'.",
            ));
        }
        if password.chars().count() < MIN_PASSWORD_CHARS
            || password.len() > MAX_PASSWORD_BYTES
            || password.contains(['\0', '\r', '\n'])
        {
            return Err(ResetAuthError::InvalidInput(
                "Passwords use 8 characters up to 128 bytes, with no line breaks.",
            ));
        }
    }
    Ok(())
}

fn posix_quote(s: &str) -> String {
    format!("'{}'", s.replace('\'', "'\\''"))
}

fn redact(text: &str, secret: Option<&str>) -> String {
    let trimmed = text.trim();
    match secret {
        Some(s) if !s.is_empty() => trimmed.replace(s, "<redacted>"),
        _ => trimmed.to_owned(),
    }
}

/// Reset or disable Hub web UI authentication on `remote`.
pub fn reset_auth(
    remote: &mut dyn Remote,
    action: &ResetAction,
) -> Result<ResetReport, ResetAuthError> {
    validate(action)?;

    let (action_name, username, secret, command, input) = match action {
        ResetAction::DisableAuth => (
            "disable-auth",
            None,
            None,
            concat!(
                "S=/data/harmony/scripts/hub_user.sh\n",
                "[ -f \"$S\" ] || S=/data/harmony/hub_user.sh\n",
                "[ -f \"$S\" ] || { echo \"hub_user.sh not found on the Hub\" >&2; exit 1; }\n",
                "sh \"$S\" disable-auth"
            )
            .to_owned(),
            Zeroizing::new(Vec::new()),
        ),
        ResetAction::SetAdmin { username, password } => {
            let trimmed = username.trim().to_owned();
            let quoted = posix_quote(&trimmed);
            let cmd = format!(
                "S=/data/harmony/scripts/hub_user.sh\n\
                 [ -f \"$S\" ] || S=/data/harmony/hub_user.sh\n\
                 [ -f \"$S\" ] || {{ echo \"hub_user.sh not found on the Hub\" >&2; exit 1; }}\n\
                 IFS= read -r pass || true\n\
                 [ -n \"$pass\" ] || {{ echo \"no password received on stdin\" >&2; exit 1; }}\n\
                 sh \"$S\" set-admin {quoted} \"$pass\""
            );
            let mut bytes = password.as_bytes().to_vec();
            bytes.push(b'\n');
            (
                "set-admin",
                Some(trimmed),
                Some(password.as_str()),
                cmd,
                Zeroizing::new(bytes),
            )
        }
    };

    let out = remote.exec(&command, &input, TIMEOUT)?;
    let stdout = redact(&out.stdout_text(), secret);
    let stderr = redact(&out.stderr_text(), secret);

    if !out.success() {
        let detail = match (stderr.is_empty(), stdout.is_empty()) {
            (false, _) => stderr,
            (true, false) => stdout,
            (true, true) => format!("exit status {:?}", out.status),
        };
        return Err(ResetAuthError::RemoteFailed(detail));
    }

    Ok(ResetReport {
        host: remote.host().to_owned(),
        action: action_name,
        username,
        output: stdout,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::Output as SshOutput;
    use std::io::Write;

    #[derive(Default)]
    struct MockRemote {
        calls: Vec<(String, Vec<u8>)>,
        reply: Option<(Option<u32>, Vec<u8>, Vec<u8>)>,
    }

    impl Remote for MockRemote {
        fn exec(
            &mut self,
            command: &str,
            input: &[u8],
            _: Duration,
        ) -> Result<SshOutput, SshError> {
            self.calls.push((command.to_owned(), input.to_vec()));
            let (status, stdout, stderr) =
                self.reply
                    .take()
                    .unwrap_or((Some(0), b"[+] ok\n".to_vec(), Vec::new()));
            Ok(SshOutput {
                status,
                stdout,
                stderr,
            })
        }

        fn exec_to(
            &mut self,
            _: &str,
            _: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            unreachable!()
        }

        fn host(&self) -> &str {
            "192.168.1.42"
        }
    }

    #[test]
    fn rejects_invalid_username_and_short_password_before_ssh() {
        let mut remote = MockRemote::default();
        for bad_user in ["", "bad:user", "has space", &"a".repeat(64)] {
            let err = reset_auth(
                &mut remote,
                &ResetAction::SetAdmin {
                    username: bad_user.to_owned(),
                    password: Zeroizing::new("secret123".to_owned()),
                },
            )
            .unwrap_err();
            assert!(matches!(err, ResetAuthError::InvalidInput(_)), "{bad_user}");
        }
        for bad_pass in ["short", "line\nbreak", &"p".repeat(129)] {
            let err = reset_auth(
                &mut remote,
                &ResetAction::SetAdmin {
                    username: "admin".to_owned(),
                    password: Zeroizing::new(bad_pass.to_owned()),
                },
            )
            .unwrap_err();
            assert!(matches!(err, ResetAuthError::InvalidInput(_)));
        }
        assert!(remote.calls.is_empty());
    }

    #[test]
    fn debug_and_error_output_redact_password() {
        let action = ResetAction::SetAdmin {
            username: "user+home@example.com".to_owned(),
            password: Zeroizing::new("SuperSecret123!".to_owned()),
        };
        let dbg = format!("{action:?}");
        assert!(!dbg.contains("SuperSecret123!"), "{dbg}");
        assert!(dbg.contains("user+home@example.com"));

        let mut remote = MockRemote {
            reply: Some((Some(1), Vec::new(), b"failed for SuperSecret123!".to_vec())),
            ..Default::default()
        };
        let err = reset_auth(&mut remote, &action).unwrap_err();
        assert!(!err.to_string().contains("SuperSecret123!"), "{err}");
    }

    #[test]
    fn runs_disable_auth_and_set_admin_with_email_over_stdin() {
        let mut remote = MockRemote::default();
        let rep = reset_auth(&mut remote, &ResetAction::DisableAuth).unwrap();
        assert_eq!(rep.action, "disable-auth");
        assert_eq!(rep.username, None);
        assert!(remote.calls[0].0.contains("disable-auth"));
        assert!(remote.calls[0].1.is_empty());

        let rep = reset_auth(
            &mut remote,
            &ResetAction::SetAdmin {
                username: " user+home@example.com ".to_owned(),
                password: Zeroizing::new("pass$word!1".to_owned()),
            },
        )
        .unwrap();
        assert_eq!(rep.action, "set-admin");
        assert_eq!(rep.username.as_deref(), Some("user+home@example.com"));
        assert!(remote.calls[1]
            .0
            .contains("set-admin 'user+home@example.com'"));
        assert!(!remote.calls[1].0.contains("pass$word!1"));
        assert_eq!(remote.calls[1].1, b"pass$word!1\n");
    }
}
