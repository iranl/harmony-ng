//! What the setup app needs only on macOS: the menu bar (Command-Q, and an Edit menu whose
//! commands reach the text fields), and the Harmony-NG folder when the system runs the app from a
//! copy of it.

use std::path::{Path, PathBuf};

use gpui::{App, KeyBinding, Menu, MenuItem, OsAction};
use hng_core::hub::backup;

use crate::text_field::{Copy, Cut, Paste, SelectAll};
use crate::Quit;

/// The app menu and the Edit menu. macOS shows the Edit commands' keys from the text fields'
/// bindings (`text_field::bind_keys`).
pub fn menus(cx: &mut App) {
    cx.on_action(|_: &Quit, cx| cx.quit());
    cx.bind_keys([KeyBinding::new("cmd-q", Quit, None)]);
    cx.set_menus(vec![
        Menu {
            name: "Harmony-NG Setup".into(),
            items: vec![MenuItem::action("Quit Harmony-NG Setup", Quit)],
            disabled: false,
        },
        Menu {
            name: "Edit".into(),
            items: vec![
                MenuItem::os_action("Cut", Cut, OsAction::Cut),
                MenuItem::os_action("Copy", Copy, OsAction::Copy),
                MenuItem::os_action("Paste", Paste, OsAction::Paste),
                MenuItem::separator(),
                MenuItem::os_action("Select All", SelectAll, OsAction::SelectAll),
            ],
            disabled: false,
        },
    ]);
}

/// A downloaded app opened where it was unpacked runs from a random read-only copy (App
/// Translocation), away from the Harmony-NG folder it sits in. The folder is then found from the
/// app's real place, and named to `hng-core` with [`backup::FOLDER_ENV`]. Called at the start of
/// `main`, before any other thread.
pub fn find_folder_when_translocated() {
    if std::env::var_os(backup::FOLDER_ENV).is_some() {
        return;
    }
    let Some(bundle) = std::env::current_exe().ok().as_deref().and_then(bundle_of) else {
        return;
    };
    let Some(original) = translocation::original_path(&bundle) else {
        return;
    };
    let starts = original.parent().map(Path::to_owned);
    let starts = starts
        .as_deref()
        .and_then(backup::packaged_folder)
        .into_iter()
        .chain(starts);
    if let Some(folder) = backup::find_harmony_folder(None, starts) {
        std::env::set_var(backup::FOLDER_ENV, folder);
    }
}

/// The `.app` that holds `exe`.
fn bundle_of(exe: &Path) -> Option<PathBuf> {
    exe.ancestors()
        .find(|p| p.extension().is_some_and(|e| e == "app"))
        .map(Path::to_owned)
}

mod translocation {
    //! The Security framework's calls for App Translocation (macOS 10.12 and later).
    use std::os::raw::c_void;
    use std::path::{Path, PathBuf};

    use core_foundation::base::TCFType;
    use core_foundation::url::{CFURLRef, CFURL};

    #[link(name = "Security", kind = "framework")]
    extern "C" {
        fn SecTranslocateIsTranslocatedURL(
            path: CFURLRef,
            is_translocated: *mut bool,
            error: *mut *mut c_void,
        ) -> bool;
        fn SecTranslocateCreateOriginalPathForURL(
            translocated: CFURLRef,
            error: *mut *mut c_void,
        ) -> CFURLRef;
    }

    /// Where the bundle at `path` really is, when the system runs it from a translocated copy.
    pub fn original_path(path: &Path) -> Option<PathBuf> {
        let url = CFURL::from_path(path, true)?;
        let mut translocated = false;
        // SAFETY: `url` is a valid CFURL for the call; the error out-pointer may be null.
        let asked = unsafe {
            SecTranslocateIsTranslocatedURL(
                url.as_concrete_TypeRef(),
                &mut translocated,
                std::ptr::null_mut(),
            )
        };
        if !asked || !translocated {
            return None;
        }
        // SAFETY: as above; a non-null result is a CFURL we own (the Create rule).
        let original = unsafe {
            SecTranslocateCreateOriginalPathForURL(url.as_concrete_TypeRef(), std::ptr::null_mut())
        };
        if original.is_null() {
            return None;
        }
        // SAFETY: non-null and owned, per the Create rule.
        unsafe { CFURL::wrap_under_create_rule(original) }.to_path()
    }
}

#[cfg(test)]
mod tests {
    use std::path::Path;

    #[test]
    fn the_bundle_of_the_program() {
        let exe = Path::new("/x/Harmony-NG/Harmony-NG Setup.app/Contents/MacOS/harmony-ng-setup");
        assert_eq!(
            super::bundle_of(exe).as_deref(),
            Some(Path::new("/x/Harmony-NG/Harmony-NG Setup.app"))
        );
        assert_eq!(
            super::bundle_of(Path::new("/x/target/debug/harmony-ng-setup")),
            None
        );
    }

    #[test]
    fn a_bundle_that_is_not_translocated() {
        assert_eq!(
            super::translocation::original_path(&std::env::temp_dir()),
            None
        );
    }
}

/// GPUI's drawn fields have no native NSTextField for macOS to fill. Ask
/// Passwords explicitly, only for an existing account on a real Hub.
pub fn autofill_button(cx: &mut gpui::Context<crate::Setup>) -> impl gpui::IntoElement {
    use crate::flows::{Flow, WORK};
    use crate::install::Stop;

    crate::secondary_button(
        "hub-autofill",
        "AutoFill with Passwords",
        cx,
        |setup, _, cx| {
            let flow = setup.flow;
            let attempt = setup.login.attempt.clone();
            let host = match flow {
                Some(Flow::Plugins) => setup.plugins.host.clone(),
                Some(Flow::Remotes) => setup.remotes.host.clone(),
                _ => None,
            };
            let Some(host) = host else { return };
            let task = cx.spawn(async move |this, cx| {
                let result = hng_apple_passwords::pick().await;
                this.update(cx, |setup, cx| {
                    if setup.flow != flow || setup.step != WORK || !setup.login.attempt.current(&attempt) || !setup.show_login() {
                        return;
                    }
                    let problem = match flow {
                        Some(Flow::Plugins) => {
                            let p = &mut setup.plugins;
                            if p.host.as_ref() != Some(&host)
                                || p.busy.is_some()
                                || !p.auth.as_ref().is_some_and(|a| a.auth_enabled)
                                || p.session.as_ref().is_some_and(|s| s.signed_in())
                            {
                                return;
                            }
                            &mut p.problem
                        }
                        Some(Flow::Remotes) => {
                            let r = &mut setup.remotes;
                            if r.host.as_ref() != Some(&host)
                                || r.busy.is_some()
                                || r.session.is_some()
                            {
                                return;
                            }
                            &mut r.problem
                        }
                        _ => return,
                    };
                    match result {
                        Ok(Some(login)) => {
                            setup.login.autofill(&login.username, &login.password, cx);
                            *problem = None;
                        }
                        Ok(None) => return,
                        Err(help) => *problem = Some(Stop::new("AutoFill unavailable", help)),
                    }
                    cx.notify();
                })
                .ok();
            });
            setup._work.push(task);
        },
    )
}
