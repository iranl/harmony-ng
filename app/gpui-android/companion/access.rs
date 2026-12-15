//! Android's Companion client keeps the selected factory identity across token
//! changes. Never silently repoint an open editor to a different Hub.
use super::{Hub, HubError, HubResult, StoredLogin, Value};
use crate::store;

impl Hub {
    pub(crate) fn check_unit(&self, current: Option<&str>) -> HubResult<()> {
        let id = current.filter(|v| store::factory_id(v));
        if let Some(value) = id {
            let _ = self.unit.set(value.to_owned());
        }
        if self.unit.get().map(String::as_str) == id {
            Ok(())
        } else {
            Err(HubError::Bad(
                "Hub identity changed. Select your Hub again.".into(),
            ))
        }
    }

    /// Changing configuration requires fresh authorization on the same Hub.
    /// Ordinary control traffic uses the live connection and must never wait
    /// behind a management probe or be retried after a disconnect.
    pub(super) fn check_edit(&self, path: &str, body: Option<&Value>) -> HubResult<()> {
        if matches!(
            path,
            "/api/activity"
                | "/api/poweroff"
                | "/api/ir-send"
                | "/api/activity/help"
                | "/api/activity/help/answer"
                | "/api/update-check"
        ) {
            return Ok(());
        }
        if self.unit.get().is_none() {
            return Err(HubError::Bad(
                "Couldn’t verify this Hub’s identity. Reconnect before making changes.".into(),
            ));
        }
        let me = self.me()?;
        let status = self.get("/api/status")?;
        if path == "/api/system-action"
            && self.token().is_none()
            && body.is_some_and(|b| b["action"] == "auth" && b["authEnabled"] == true)
            && !me.auth_enabled
            && status["auth_enabled"] == false
        {
            return Ok(());
        }
        if !me.verified()
            || me.role.as_deref() != Some("admin")
            || status["auth_enabled"] != true
            || status["role"] != "admin"
        {
            return Err(HubError::Status(
                403,
                "Verify administrator access on this Hub before making changes.".into(),
            ));
        }
        Ok(())
    }

    /// Keep a short-lived login until Keystore has round-tripped the new PAT.
    /// Even if the vault fails between the probe and the write, no password is
    /// submitted twice. Revoke the unused grant on the issuing Hub.
    pub(super) fn android_remember(
        &self,
        session: StoredLogin,
    ) -> (StoredLogin, Result<(), String>) {
        if session.token_id.is_some() || session.unit.is_none() || !store::can_remember() {
            return (session, Err("Temporary session only".into()));
        }
        let name = super::token_name(&store::device_name(), &store::today());
        let checked = self.with_token(Some(session.token.clone()));
        if !checked
            .get("/api/status")
            .is_ok_and(|s| s["hub_id"].as_str() == session.unit.as_deref())
        {
            return (session, Err("Couldn’t confirm this Hub for storage".into()));
        }
        let grant = match self.personal_login(&session, &name) {
            Ok(Some(login)) => login,
            _ => return (session, Err("Couldn’t verify a remembered login".into())),
        };
        match store::save_login(&self.origin, &grant) {
            Ok(()) => {
                let _ = self.revoke(&session);
                (grant, Ok(()))
            }
            Err(_) => {
                store::forget_rejected(&self.origin, &grant.token);
                let error = if self.revoke(&grant).is_ok() {
                    "Couldn’t store the new login"
                } else {
                    "Couldn’t confirm revocation. Remove the unused token on the Hub."
                };
                (session, Err(error.into()))
            }
        }
    }
}
