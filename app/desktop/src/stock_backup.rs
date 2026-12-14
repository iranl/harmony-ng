//! A required, read-only checkpoint inside Install. The saved page is a
//! terminal state until the owner explicitly chooses to stop or continue.
use super::*;
use hng_core::{
    hub::{
        status,
        stock_export::{self as export, fixture, Receipt},
        unit_id::UnitId,
    },
    hub_ssh::{self as ssh, SshError},
    owner_key,
};
use install::Stop;
use std::path::{Path, PathBuf};

const TRUST_MISSING: &str = "No trusted Hub record";
const TRUST_SELECTED: &str = "Trusted-hosts file selected";
#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Rehearsal {
    Files(fixture::Case),
    ChooseTrust,
}
#[derive(Clone)]
struct Selection {
    target: install::Target,
    backend: Backend,
    hosts: Option<PathBuf>,
    rehearsal: Option<Rehearsal>,
}
impl Selection {
    fn matches(&self, current: &install::Target, backend: Backend) -> bool {
        self.backend == backend
            && self.target.address == current.address
            && self.target.unit == current.unit
            && self.target.old_setup == current.old_setup
            && (backend == Backend::Simulated || current.unit.is_some())
    }
    fn unit(&self) -> Result<UnitId, Stop> {
        match self.backend {
            Backend::Usb => self.target.unit.ok_or_else(install::identity_stop),
            Backend::Simulated => Ok(fixture::unit()),
        }
    }
}

#[derive(Clone)]
pub(super) struct Saved {
    selected: Selection,
    receipt: Receipt,
}

/// Constructed only in response to the Continue button, never by saving a file.
#[derive(Clone)]
pub(super) struct Approval(Saved);
impl Approval {
    pub(super) fn matches(&self, target: &install::Target, backend: Backend) -> bool {
        self.0.selected.matches(target, backend)
    }
    pub(super) fn verify_file(&self, target: &install::Target) -> Result<(), Stop> {
        if !self.matches(target, self.0.selected.backend) {
            return Err(install::identity_stop());
        }
        self.0
            .receipt
            .verify(self.0.selected.unit()?)
            .map_err(backup_problem)
    }
}

#[derive(Clone)]
pub(super) struct Failure {
    selected: Selection,
    stop: Stop,
}
pub(super) enum Page {
    Busy(Arc<Mutex<String>>),
    Failed(Arc<Failure>),
    Saved(Box<Saved>),
    /// A preview can exercise both decisions without invoking any installer.
    PreviewComplete,
}

fn access_problem(error: &SshError) -> Stop {
    match error {
        SshError::KnownHostsFile{..}=>Stop::new(TRUST_MISSING,
            "Choose the existing known_hosts file you used to connect to this Hub. Setup won’t add or replace a key."),
        SshError::HostKeyChanged{..}=>Stop::new("The Hub’s SSH identity changed",
            "Stop here. Confirm the selected Hub and its trusted record before retrying. Don’t remove the old entry."),
        SshError::Key{..}|SshError::NotAuthorized{..}=>Stop::new("Owner access wasn’t accepted",
            "Use the computer and existing owner key authorized for this Hub. Setup won’t change access."),
        _=>Stop::new("The SSH connection stopped",
            "Keep USB connected, check the Hub’s network and wait for it to finish starting. Then retry."),
    }
}
fn backup_problem(error: export::Error) -> Stop {
    use export::Error as E;
    let title = match error {
        E::Connection => "The SSH connection stopped",
        E::Identity => "The selected Hub changed",
        E::Folders => "Check the Logitech Hub",
        E::Tools => "No supported way to copy the settings",
        E::Metadata => "The Hub couldn’t provide file metadata",
        E::Unsupported => "Some files can’t be copied safely",
        E::Read => "Couldn’t read all the settings",
        E::Changed => "The settings changed",
        E::Archive => "The archive is incomplete",
        E::Digest => "The backup could not be verified",
        E::Local => "Couldn’t save the archive here",
    };
    let detail=match error {
        E::Tools=>"The Hub couldn’t create a TAR and Setup couldn’t read the full file list and metadata. No tool was uploaded. Keep the Hub on Logitech firmware.".to_owned(),
        E::Metadata=>"The Hub lacks TAR and Setup couldn’t verify each file’s size, time and ownership. Nothing was uploaded. Leave this Hub on Logitech firmware.".to_owned(),
        E::Archive=>"Setup needs a readable /data folder and a complete /cache folder. An empty cache must be confirmed on the Hub.".to_owned(),
        E::Digest=>"Check that the TAR and its SHA-256 file are still together and unchanged. Retry to make a new backup.".to_owned(),
        E::Connection=>"Keep USB connected and check Wi-Fi. Wait for the Hub to finish starting, then retry.".to_owned(),
        _=>error.to_string()
    };
    Stop::new(title, detail)
}

/// Always choose a private application data directory, never the working
/// directory, Downloads, or a Parallels share containing the unzipped app.
fn private_root() -> Result<PathBuf, Stop> {
    #[cfg(windows)]
    let base = std::env::var_os("LOCALAPPDATA").map(PathBuf::from);
    #[cfg(target_os = "macos")]
    let base =
        std::env::var_os("HOME").map(|h| PathBuf::from(h).join("Library/Application Support"));
    #[cfg(target_os = "linux")]
    let base = crate::linux::backup_path();
    let base = base
        .filter(|p| p.is_absolute())
        .ok_or_else(|| backup_problem(export::Error::Local))?;
    #[cfg(windows)]
    if !matches!(base.components().next(),Some(std::path::Component::Prefix(p)) if matches!(p.kind(),std::path::Prefix::Disk(_)))
    {
        return Err(backup_problem(export::Error::Local));
    }
    if base.components().any(|p| {
        p.as_os_str()
            .to_string_lossy()
            .to_ascii_lowercase()
            .starts_with("onedrive")
    }) {
        return Err(backup_problem(export::Error::Local));
    }
    Ok(base.join("Harmony-NG").join("Backups").join("Logitech"))
}

fn checked_session(selection: &Selection) -> Result<ssh::Session, Stop> {
    if selection.backend != Backend::Usb {
        return Err(install::identity_stop());
    }
    selection
        .target
        .verify_usb(&status::over_usb().map_err(|e| install::usb_stop(&e))?)?;
    let host = install::host_at(&selection.target.address)?;
    let key = owner_key::ssh_dir()
        .ok()
        .and_then(|dir| owner_key::find(&dir).ok().flatten())
        .ok_or_else(|| {
            Stop::new(
                "Existing owner key needed",
                "Use the computer already authorized for this Hub.",
            )
        })?;
    let hosts = selection.hosts.as_deref().ok_or_else(|| {
        Stop::new(
            TRUST_MISSING,
            "Choose an existing known_hosts file for the selected Hub.",
        )
    })?;
    ssh::Session::connect_trusted(&host, &key.private_path, hosts).map_err(|e| access_problem(&e))
}

pub(super) fn demo_case(state: &str) -> Rehearsal {
    use fixture::Case::*;
    Rehearsal::Files(match state {
        "install-backup-trust" => return Rehearsal::ChooseTrust,
        "install-backup-no-metadata" => NoMetadata,
        "install-backup-no-tar" => NoTar,
        "install-backup-no-find" => NoFind,
        "install-backup-no-tools" => NoTools,
        "install-backup-empty" => EmptyCache,
        "install-backup-interrupted" => Interrupted,
        "install-backup-missing" => MissingRoot,
        "install-backup-truncated" => Truncated,
        _ => Good,
    })
}
fn copy(selected: Selection, progress: &Arc<Mutex<String>>) -> Result<Saved, Stop> {
    let unit = selected.unit()?;
    let mut last = None;
    let mut notify = |stage| {
        use export::{Method, Progress::*};
        let msg = match stage {
            Checking => "Checking the Hub and its built-in tools".to_owned(),
            CheckingFiles => "Checking the file list on the Hub".into(),
            Copying(method, bytes) => {
                let tenth = bytes * 10 / 1_048_576;
                if last == Some(tenth) {
                    return;
                }
                last = Some(tenth);
                let what = if method == Method::ComputerArchive {
                    "Creating the TAR on this computer"
                } else {
                    "Reading the Hub’s TAR"
                };
                format!("{what}  ·  {:.1} MiB", tenth as f64 / 10.)
            }
            Verifying => "Reading the archive back and verifying SHA-256".into(),
        };
        *progress.lock().unwrap_or_else(|e| e.into_inner()) = msg;
    };
    let receipt=match selected.backend {
        Backend::Usb=>{
            let mut remote=checked_session(&selected)?;
            let dir=unit.backup_dir(&private_root()?);
            export::export(&mut remote,unit,&dir,&mut notify)
        }
        Backend::Simulated=>{
            #[cfg(not(test))]
            let dir=std::env::temp_dir().join("Harmony-NG Preview").join("Simulated Hub");
            #[cfg(test)]
            let dir=tests::fixture_dir();
            let case=match selected.rehearsal {
                Some(Rehearsal::Files(case))=>case,
                Some(Rehearsal::ChooseTrust) if selected.hosts.is_none()=>return Err(Stop::new(TRUST_MISSING,
                    "Choose the existing known_hosts file you used to connect to this Hub. Setup won’t add or replace a key.")),
                Some(Rehearsal::ChooseTrust)=>fixture::Case::NoTar,
                None=>fixture::Case::Good,
            };
            fixture::capture(case,&dir,&mut notify)
        }
    }.map_err(backup_problem)?;
    Ok(Saved { selected, receipt })
}

fn approve(
    saved: Saved,
    current: &install::Target,
    backend: Backend,
    resume: bool,
) -> Result<Approval, Stop> {
    if !saved.selected.matches(current, backend) {
        return Err(install::identity_stop());
    }
    let approval = Approval(saved);
    approval.verify_file(current)?;
    if backend == Backend::Usb && !resume {
        let mut remote = checked_session(&approval.0.selected)?;
        export::verify_selected(&mut remote, approval.0.selected.unit()?)
            .map_err(backup_problem)?;
    }
    Ok(approval)
}

impl Setup {
    pub(super) fn copying_stock(&self) -> bool {
        matches!(self.stock_backup, Some(Page::Busy(_)))
    }

    pub(super) fn backup_target(&self) -> Option<install::Target> {
        if cfg!(feature = "upgrade-only")
            || self.flow != Some(Flow::Install)
            || self.step != INSTALL
            || self.install.running
            || self.missing_stock_key
        {
            return None;
        }
        let target = self.install_target()?;
        let hub = self.found()?;
        if !matches!(hub.system, System::Stock { .. }) {
            return None;
        }
        if self.backend == Backend::Usb
            && (target.unit.is_none() || (cfg!(target_os = "linux") && !hub.standard_stock_hub()))
        {
            return None;
        }
        Some(target)
    }

    pub(super) fn begin_settings_backup(&mut self, cx: &mut Context<Self>) {
        if self.stock_backup.is_some() {
            return;
        }
        let Some(target) = self.backup_target() else {
            return;
        };
        if let Some(approval) = self
            .backup_approval
            .as_ref()
            .filter(|_| self.install.stop.is_some())
        {
            if approval.matches(&target, self.backend) {
                self.stock_backup = Some(Page::Saved(Box::new(approval.0.clone())));
                cx.notify();
            }
            return;
        }
        let hosts = if self.backend == Backend::Usb {
            ssh::known_hosts_file()
        } else {
            None
        };
        self.collect_settings(
            Selection {
                target,
                backend: self.backend,
                hosts,
                rehearsal: self.backup_rehearsal,
            },
            cx,
        );
    }

    fn collect_settings(&mut self, selected: Selection, cx: &mut Context<Self>) {
        if self.copying_stock()
            || !self
                .backup_target()
                .is_some_and(|target| selected.matches(&target, self.backend))
        {
            return;
        }
        let progress = Arc::new(Mutex::new(
            "Checking USB and existing owner access".to_owned(),
        ));
        self.stock_backup = Some(Page::Busy(progress.clone()));
        cx.notify();
        let current = progress.clone();
        cx.spawn(async move |this, cx| loop {
            cx.background_executor()
                .timer(Duration::from_millis(275))
                .await;
            if !this
                .update(cx, |view, cx| {
                    if !view.backup_running(&current) {
                        return false;
                    }
                    cx.notify();
                    true
                })
                .unwrap_or(false)
            {
                return;
            }
        })
        .detach();
        cx.spawn(async move |this, cx| {
            let selection = selected.clone();
            let shared = progress.clone();
            let result = cx
                .background_executor()
                .spawn(async move { copy(selection, &shared) })
                .await;
            let _ = this.update(cx, |view, cx| {
                if !view.backup_running(&progress) {
                    return;
                }
                let still_here = view
                    .backup_target()
                    .is_some_and(|t| selected.matches(&t, view.backend));
                view.stock_backup = Some(match result {
                    Ok(saved) if still_here => Page::Saved(Box::new(saved)),
                    other => Page::Failed(Arc::new(Failure {
                        selected,
                        stop: other.err().unwrap_or_else(install::identity_stop),
                    })),
                });
                cx.notify();
            });
        })
        .detach();
    }
    fn backup_running(&self, id: &Arc<Mutex<String>>) -> bool {
        matches!(&self.stock_backup,Some(Page::Busy(p)) if Arc::ptr_eq(p,id))
    }
    fn retry_backup(&mut self, cx: &mut Context<Self>) {
        let Some(Page::Failed(f)) = &self.stock_backup else {
            return;
        };
        self.collect_settings(f.selected.clone(), cx);
    }

    fn choose_trust_file(&mut self, cx: &mut Context<Self>) {
        let Some(Page::Failed(previous)) = &self.stock_backup else {
            return;
        };
        if previous.stop.title != TRUST_MISSING && previous.stop.title != TRUST_SELECTED {
            return;
        }
        if self.backend == Backend::Simulated {
            if previous.selected.rehearsal != Some(Rehearsal::ChooseTrust) {
                return;
            }
            let mut selected = previous.selected.clone();
            // No picker, personal paths or trust records in the demonstration.
            selected.hosts = Some(PathBuf::from("fictional-record"));
            self.stock_backup = Some(Page::Failed(Arc::new(Failure {
                selected,
                stop: Stop::new(
                    TRUST_SELECTED,
                    "Retry to check the simulated record. No file on this computer was opened.",
                ),
            })));
            cx.notify();
            return;
        }
        let previous = previous.clone();
        let choice = cx.prompt_for_paths(gpui::PathPromptOptions {
            files: true,
            directories: false,
            multiple: false,
            prompt: Some("Use existing trusted hosts".into()),
        });
        cx.spawn(async move |this, cx| {
            let Ok(Ok(Some(paths))) = choice.await else {
                return;
            };
            let [path] = paths.as_slice() else {
                return;
            };
            let _ = this.update(cx, |view, cx| {
                if !matches!(&view.stock_backup,Some(Page::Failed(f)) if Arc::ptr_eq(f,&previous)) {
                    return;
                }
                let mut selected = previous.selected.clone();
                selected.hosts = Some(path.clone());
                view.stock_backup = Some(Page::Failed(Arc::new(Failure {
                    selected,
                    stop: Stop::new(
                        TRUST_SELECTED,
                        "Retry to check this file against the Hub. No trust records were changed.",
                    ),
                })));
                cx.notify();
            });
        })
        .detach();
    }

    fn continue_from_backup(&mut self, cx: &mut Context<Self>) {
        let Some(Page::Saved(saved)) = &self.stock_backup else {
            return;
        };
        let saved = saved.as_ref().clone();
        let selected = saved.selected.clone();
        let Some(target) = self
            .backup_target()
            .filter(|target| selected.matches(target, self.backend))
        else {
            self.stock_backup = Some(Page::Failed(Arc::new(Failure {
                selected,
                stop: install::identity_stop(),
            })));
            cx.notify();
            return;
        };
        let backend = self.backend;
        let resume = self.install.stop.is_some()
            && self.backup_approval.as_ref().is_some_and(|prior| {
                prior.matches(&target, backend) && prior.0.receipt.path() == saved.receipt.path()
            })
            && self
                .install
                .phases
                .iter()
                .zip(PHASES)
                .any(|(s, p)| p == Phase::System && !matches!(s, PhaseState::Pending));
        let progress = Arc::new(Mutex::new(
            "Rechecking the saved file and selected Hub".to_owned(),
        ));
        self.stock_backup = Some(Page::Busy(progress.clone()));
        cx.notify();
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { approve(saved, &target, backend, resume) })
                .await;
            let _ = this.update(cx, |view, cx| {
                if !view.backup_running(&progress) {
                    return;
                }
                let still_here = view
                    .backup_target()
                    .is_some_and(|t| selected.matches(&t, view.backend));
                match result {
                    Ok(approval) if still_here => {
                        view.stock_backup = None;
                        if backend == Backend::Simulated && selected.rehearsal.is_some() {
                            view.stock_backup = Some(Page::PreviewComplete);
                        } else {
                            view.start_confirmed_install(approval, cx);
                        }
                    }
                    other => {
                        view.stock_backup = Some(Page::Failed(Arc::new(Failure {
                            selected,
                            stop: other.err().unwrap_or_else(install::identity_stop),
                        })))
                    }
                }
                cx.notify();
            });
        })
        .detach();
    }

    pub(super) fn stock_backup_view(&self, cx: &mut Context<Self>) -> AnyElement {
        let stop = |cx: &mut Context<Self>| {
            secondary_button("backup-stop", "Stop here", cx, |this, _, cx| {
                this.go_start(cx)
            })
            .into_any_element()
        };
        let narrow = self.narrow || self.remotes.viewport_h < 665.;
        match self.stock_backup.as_ref().expect("checkpoint page"){
            Page::Busy(progress)=>step_layout(
                narrow,hub_illustration(HubLook::Working),"Checking your backup",
                "Keep USB and Wi-Fi connected. Setup will pause before installation.",
                notice_card(theme::primary(),"Logitech settings",progress.lock().unwrap_or_else(|e|e.into_inner()).clone()),
                div(),
            ).into_any_element(),
            Page::Failed(problem)=>{
                let again=self.backup_target().is_some_and(|t|problem.selected.matches(&t,self.backend));
                let mut body=div().flex().flex_col().gap_3()
                    .child(notice_card(theme::warning(),problem.stop.title.clone(),problem.stop.detail.clone()));
                if matches!(problem.stop.title.as_str(), TRUST_MISSING | TRUST_SELECTED) {
                    body=body.child(div().flex().child(secondary_button("backup-trust","Choose trusted-hosts file…",cx,|view,_,cx|view.choose_trust_file(cx))));
                }
                step_layout(narrow,hub_illustration(HubLook::Stopped),
                    if problem.stop.title==TRUST_SELECTED{"Ready to retry"}else{"Installation paused"},
                    "Setup needs a verified backup for this Hub. Earlier backups are safe. You can stop here.",
                    body,footer(Some(stop(cx)),primary_button("backup-retry","Retry backup",again,cx,|view,_,cx|view.retry_backup(cx))),
                ).into_any_element()
            }
            Page::Saved(saved)=>{
                let r=&saved.receipt;
                let path=r.path().to_path_buf();
                let demo=saved.selected.backend==Backend::Simulated;
                let method=match r.method(){
                    export::Method::HubArchive=>"TAR from the Hub",
                    export::Method::ComputerArchive=>"TAR built on this computer",
                };
                let dirs=if r.empty_cache(){"/data checked · /cache confirmed empty"}else{"/cache and /data checked"};
                let size=if r.bytes()<1_048_576 {format!("{} KiB",r.bytes().div_ceil(1024))}else{format!("{:.1} MiB",r.bytes() as f64/1_048_576.)};
                let summary=format!("{dirs}\n{method}  ·  {size}  ·  {} entries",r.entries());
                let show=if cfg!(windows){"Show in File Explorer"}else if cfg!(target_os="macos"){"Show in Finder"}else{"Show in folder"};
                let clipboard=path.to_string_lossy().into_owned();
                let body=div().flex().flex_col().gap_3()
                    .child(notice_card(theme::live(),"Archive and SHA-256 verified",summary))
                    .child(div().flex().flex_col().p_4().rounded_lg().gap_2().bg(theme::card())
                        .child(div().font_weight(FontWeight::MEDIUM).child(if demo{"Simulated file location"}else{"Saved on this computer"}))
                        .child(div().text_size(px(14.)).line_height(px(20.)).text_color(theme::text_variant()).child(wrapped_path(&path)))
                        .child(div().flex().flex_wrap().gap_2()
                            .child(secondary_button("backup-reveal",show,cx,move|_,_,cx|cx.reveal_path(&path)))
                            .child(secondary_button("backup-copy-path","Copy path",cx,move|_,_,cx|cx.write_to_clipboard(ClipboardItem::new_string(clipboard.clone()))))))
                    .child(div().text_size(px(14.)).line_height(px(20.)).text_color(theme::text_variant())
                        .child("Keep the TAR and its .sha256 file together in a private location. This copy covers settings. A full firmware recovery image is separate."));
                let ready=self.backup_target().is_some_and(|t|saved.selected.matches(&t,self.backend));
                // A second click in the location of Back up settings can only
                // stop the wizard. Never put install consent under that pointer.
                let next=ready.then(||secondary_button("backup-continue","Continue installation",cx,|view,_,cx|view.continue_from_backup(cx)).into_any_element());
                let address=&saved.selected.target.address;
                step_layout(narrow,hub_illustration(HubLook::Live),
                    if demo{"Preview backup verified"}else{"Your backup is ready"},
                    if demo{format!("Sample data from the simulated Hub at {address}. Stop here to keep the backup.")}else{format!("Settings saved for {address}. Stop here to keep the backup, or continue to replace the Hub firmware. Keep the Hub powered.")},
                    body,footer(next,primary_button("backup-stop","Stop here",true,cx,|view,_,cx|view.go_start(cx))),
                ).into_any_element()
            }
            Page::PreviewComplete=>step_layout(
                narrow,hub_illustration(HubLook::Live),"Preview stopped before installation",
                "Setup rechecked the sample backup after you chose Continue. No hardware was contacted.",
                notice_card(theme::live(),"Confirmation received","The real installer was not started."),
                footer(None,primary_button("preview-finish","Done",true,cx,|this,_,cx|this.go_start(cx))),
            ).into_any_element()
        }
    }
}

/// Give narrow windows break opportunities without changing the actual path
/// passed to the file manager or copied to the clipboard.
fn wrapped_path(path: &Path) -> String {
    let mut display = String::new();
    let mut count = 0;
    for c in path.to_string_lossy().chars() {
        display.push(c);
        count += 1;
        if matches!(c, '/' | '\\') || count >= 24 {
            display.push('\u{200b}');
            count = 0;
        }
    }
    display
}

#[cfg(all(test, not(feature = "upgrade-only")))]
mod tests;
