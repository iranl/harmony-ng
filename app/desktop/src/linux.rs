//! Opt-in, read-only Linux USB interface check. The CLI and GUI share the
//! same hardware path, privacy boundary and troubleshooting guidance.
use super::*;
use hng_core::usb::device::linux::{check_usb, CheckResult, UsbCheck};

#[derive(Default)]
pub enum UsbPage {
    #[default]
    Closed,
    Ready(DeviceKind),
    Checking(DeviceKind),
    Result(Summary, bool),
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum DeviceKind {
    Hub,
    Remote,
}

pub struct Summary {
    kind: DeviceKind,
    title: &'static str,
    advice: &'static str,
    report: String,
    model: Option<hng_core::hub::remotes::Model>,
    code: i32,
}

fn advice(result: CheckResult) -> (&'static str, &'static str) {
    use CheckResult::*;
    match result {
        HarmonyNg => ("Harmony-NG answered", "Setup read the USB status. You can unplug the cable when you’re done. Upgrades use your local network."),
        Stock => ("Standard Logitech Hub detected", "Setup confirmed the USB interface and factory identity. No settings were changed."),
        StockUnverified => ("Logitech software answered", "USB works, but Setup could not verify a standard Hub and factory identity for installation. Wait for startup and check again."),
        NotFound => ("No Hub detected", "Use a micro-USB data cable and plug one Hub directly into this computer. Wait for it to start. The Pro 2400 Hub uses Ethernet."),
        Multiple => ("More than one candidate", "Disconnect other Harmony devices, then check again. Setup did not open a device."),
        Permission => ("USB access needed", "Install the included 70-harmony-ng.rules file as described in the Linux guide. Reconnect the Hub and run Setup as your regular desktop user."),
        Busy => ("USB interface in use", "Close other Harmony tools. If the interface stays busy, reconnect the Hub and try again."),
        Disconnected => ("Hub disconnected", "Reconnect the data cable, wait for startup and check again."),
        Unsupported => ("No compatible interface", "Setup needs a HID interface with 64-byte interrupt reports. Check the cable and make sure the Hub isn’t using its port for USB accessories."),
        Ambiguous => ("Several compatible interfaces", "Setup could not choose one safely. Share the report and the model with the project."),
        Timeout => ("Hub did not reply", "Wait for the Hub to finish starting, close other Harmony tools and check again."),
        Refused => ("USB replied but status is unavailable", "This device declined the status requests. USB Wi-Fi setup may be disabled. You can still use network management."),
        InvalidReply => ("Unexpected USB reply", "Check that only a Hub is connected. Reconnect it and try again."),
        Enumeration | Open | Configuration | Claim | Transfer => ("Couldn’t complete the USB check", "Reconnect the Hub using a data cable and close other USB tools. The report shows which step failed."),
    }
}

// The model names include an unverified Pro ID shared with other hardware.
// Report only the product ID that actually enumerated.
fn report(check: &UsbCheck) -> String {
    let mut text = format!(
        "Harmony-NG Setup {} · Linux {}\nUSB candidates {} · {:?}",
        env!("CARGO_PKG_VERSION"),
        std::env::consts::ARCH,
        check.hubs,
        check.result
    );
    if let Some(model) = check.model {
        text.push_str(&format!("\nUSB 046d:{:04x}", model.product_id()));
    }
    if let Some(hid) = check.interface {
        let out = hid
            .output
            .map(|ep| format!("OUT 0x{ep:02x}"))
            .unwrap_or_else(|| "SET_REPORT".into());
        text.push_str(&format!(
            " · HID {} · IN 0x{:02x} · {out} · 64 B",
            hid.number, hid.input
        ));
    }
    text
}

fn inspect(kind: DeviceKind) -> Summary {
    if kind == DeviceKind::Remote {
        // The packaged, pinned helper returns a private per-unit token to
        // Setup for installs. Never put that token in a USB report.
        let result = std::env::current_exe()
            .ok()
            .and_then(|exe| hng_core::hub::backup::packaged_folder(exe.parent()?))
            .ok_or_else(|| "bundle".to_string())
            .and_then(|folder| handset::run(&folder, "usb-check", ""));
        return remote_report(result);
    }
    let hub = check_usb();
    let (title, advice) = advice(hub.result);
    let code = match hub.result {
        CheckResult::NotFound => 6,
        CheckResult::Permission => 7,
        result if result.passed() => 0,
        _ => 1,
    };
    Summary {
        kind,
        title,
        advice,
        code,
        report: report(&hub),
        model: None,
    }
}

fn remote_report(result: Result<hng_core::remote::Handset, String>) -> Summary {
    let (model, description, title, advice, code) = match result {
        Ok(h) => {
            // Use the known model list, never arbitrary helper or device text.
            let drawing = handset::drawing(&h.model);
            (
                Some(drawing),
                format!(
                    "Logitech firmware · {} · Factory identity verified",
                    drawing.name()
                ),
                "Stock touchscreen detected",
                "Setup verified the model and factory identity. Nothing was changed.",
                0,
            )
        }
        Err(code) => {
            let (title, status) = match code.as_str() {
                "usb" => ("No touchscreen detected", 6),
                "network" => ("USB network mode detected", 8),
                "access" => ("USB access needed", 7),
                "multiple" => ("Multiple USB devices detected", 1),
                "stock_identity" | "identity" | "unsupported" => ("Cannot verify this remote", 1),
                "bundle" => ("Remote helper unavailable", 1),
                _ => ("USB check incomplete", 1),
            };
            (None, title.to_string(), title, handset::help(&code), status)
        }
    };
    Summary {
        kind: DeviceKind::Remote,
        title,
        advice,
        code,
        model,
        report: format!(
            "Harmony-NG Setup {} · Linux {} · Touchscreen USB\n{description}",
            env!("CARGO_PKG_VERSION"),
            std::env::consts::ARCH
        ),
    }
}

pub fn cli(kind: DeviceKind) -> i32 {
    if Backend::from_env() == Backend::Simulated {
        eprintln!("USB checks are unavailable in preview mode. No device was opened.");
        return 2;
    }
    let Summary {
        title,
        advice,
        report,
        code,
        ..
    } = inspect(kind);
    println!("{report}\n{title}. {advice}");
    code
}

impl Setup {
    fn check_usb(&mut self, kind: DeviceKind, cx: &mut Context<Self>) {
        if self.backend == Backend::Simulated || matches!(self.usb_page, UsbPage::Checking(_)) {
            return;
        }
        self.usb_page = UsbPage::Checking(kind);
        cx.notify();
        cx.spawn(async move |this, cx| {
            let check = cx
                .background_executor()
                .spawn(async move { inspect(kind) })
                .await;
            let _ = this.update(cx, |this, cx| {
                this.usb_page = UsbPage::Result(check, false);
                cx.notify();
            });
        })
        .detach();
    }

    pub fn usb_screen(&self, cx: &mut Context<Self>) -> AnyElement {
        use DeviceKind::*;
        let checking = matches!(self.usb_page, UsbPage::Checking(_));
        let kind = match &self.usb_page {
            UsbPage::Result(summary, _) => summary.kind,
            UsbPage::Checking(kind) | UsbPage::Ready(kind) => *kind,
            UsbPage::Closed => Hub,
        };
        let mut look = if checking {
            HubLook::Searching
        } else {
            HubLook::Unplugged
        };
        let mut drawing = None;
        let mut content = div().flex().flex_col().gap_3();
        if !checking {
            let mut types = div().flex().flex_wrap().gap_2();
            for (k, id, name) in [
                (Hub, "usb-hub", "Hub"),
                (Remote, "usb-remote", "Touchscreen"),
            ] {
                let select = move |this: &mut Self, _: &mut Window, cx: &mut Context<Self>| {
                    if kind != k {
                        this.usb_page = UsbPage::Ready(k);
                        cx.notify();
                    }
                };
                types = types.child(if k == kind {
                    primary_button(id, name, true, cx, select).into_any_element()
                } else {
                    secondary_button(id, name, cx, select).into_any_element()
                });
            }
            content = content.child(types);
        }
        let label = match &self.usb_page {
            UsbPage::Result(summary, copied) => {
                drawing = summary.model;
                let color = if summary.code == 0 {
                    look = HubLook::Live;
                    theme::live()
                } else {
                    theme::warning()
                };
                let text = summary.report.clone();
                content = content
                    .child(notice_card(color, summary.title, summary.advice))
                    .child(
                        div()
                            .text_size(px(13.0))
                            .text_color(theme::text_variant())
                            .child(text.clone()),
                    )
                    .child(
                        div()
                            .flex()
                            .flex_wrap()
                            .gap_2()
                            .child(secondary_button(
                                "usb-copy",
                                if *copied { "Copied" } else { "Copy report" },
                                cx,
                                move |this, _, cx| {
                                    cx.write_to_clipboard(ClipboardItem::new_string(text.clone()));
                                    if let UsbPage::Result(_, copied) = &mut this.usb_page {
                                        *copied = true;
                                        cx.notify();
                                    }
                                },
                            ))
                            .child(secondary_button(
                                "usb-issues",
                                "Open GitHub Issues",
                                cx,
                                |_, _, cx| {
                                    // Open a blank form. Only the user can share the report.
                                    cx.open_url("https://github.com/avias8/harmony-ng/issues/new?template=linux-usb.yml");
                                },
                            )),
                    );
                "Check again"
            }
            _ if self.backend == Backend::Simulated => {
                content = content.child(
                    "Preview mode never opens USB. Launch Setup normally for a hardware check.",
                );
                "Check USB"
            }
            UsbPage::Checking(_) => {
                content =
                    content.child("Reading the USB interface and waiting for a status reply…");
                "Checking…"
            }
            _ => {
                content = content.child(match kind {
                    Hub => "Connect one Hub directly with a micro-USB data cable. Wait for it to start, then choose Check USB.",
                    Remote => "Connect one charged Logitech touchscreen directly with a data cable. Wake it and choose Check USB. Leave the charging dock disconnected.",
                });
                "Check USB"
            }
        };
        let back = (!checking).then(|| {
            secondary_button("usb-back", "Back", cx, |this, _, cx| {
                this.usb_page = UsbPage::Closed;
                cx.notify();
            })
            .into_any_element()
        });
        let art = match kind {
            Hub => hub_illustration(look).into_any_element(),
            Remote => remote_art::remote_image(
                drawing.unwrap_or(hng_core::hub::remotes::Model::Elite),
                (self.remotes.viewport_h - 180.0).clamp(300.0, 400.0),
                |_| false,
                0.0,
                false,
            )
            .into_any_element(),
        };
        let check = primary_button(
            "usb-check",
            label,
            !checking && self.backend != Backend::Simulated,
            cx,
            move |this, _, cx| this.check_usb(kind, cx),
        );
        step_layout(
            self.narrow,
            art,
            "Check USB connection",
            "This read-only test leaves settings and firmware unchanged. Reports exclude serial numbers, Wi-Fi details and addresses. Nothing is uploaded.",
            content,
            footer(back, check),
        )
        .into_any_element()
    }
}

/// The web directory is uploaded recursively. Reject foreign files, symlinks
/// and special files, even when all expected file digests are correct.
pub fn check_inventory(
    folder: &std::path::Path,
    pins: &std::collections::BTreeMap<String, String>,
) -> Result<(), String> {
    let invalid = || {
        "Unexpected Hub files. Reinstall Setup or extract the complete archive into an empty folder.".to_string()
    };
    let mut todo = vec![folder.to_owned()];
    while let Some(dir) = todo.pop() {
        if dir.is_symlink() {
            return Err(invalid());
        }
        for entry in std::fs::read_dir(&dir).map_err(|_| invalid())? {
            let path = entry.map_err(|_| invalid())?.path();
            let name = path
                .strip_prefix(folder)
                .ok()
                .and_then(|p| p.to_str())
                .ok_or_else(invalid)?;
            let kind = path.symlink_metadata().map_err(|_| invalid())?.file_type();
            if kind.is_dir()
                && pins.keys().any(|p| {
                    p.strip_prefix(name)
                        .is_some_and(|tail| tail.starts_with('/'))
                })
            {
                todo.push(path);
            } else if !kind.is_file() || !pins.contains_key(name) {
                return Err(invalid());
            }
        }
    }
    Ok(())
}

/// Keep backups outside /usr and downloaded archives. The same private
/// directory remains available after installing a different package version.
pub fn backup_path() -> Option<std::path::PathBuf> {
    use std::path::PathBuf;
    let absolute = |name| {
        std::env::var_os(name)
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
    };
    absolute("XDG_STATE_HOME")
        .or_else(|| absolute("HOME").map(|home| home.join(".local/state")))
        .map(|root| root.join("harmony-ng/backups"))
}

pub fn private_directory(dir: &std::path::Path) -> std::io::Result<()> {
    use std::os::unix::fs::{DirBuilderExt, PermissionsExt};
    std::fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(dir)?;
    let meta = dir.symlink_metadata()?;
    if !meta.is_dir() || meta.permissions().mode() & 0o077 != 0 {
        return Err(std::io::Error::new(
            std::io::ErrorKind::PermissionDenied,
            "Choose a private backup directory accessible only to your account.",
        ));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use hng_core::usb::device::{linux::HidInterface, Model};

    #[test]
    fn release_inventory_is_closed() {
        use std::os::unix::fs::symlink;
        let base = std::env::temp_dir().join(format!("hng-verify-{}", std::process::id()));
        std::fs::create_dir(&base).unwrap();
        let root = base.join("www");
        std::fs::create_dir(&root).unwrap();
        let pins =
            std::collections::BTreeMap::from([("www/index.html".to_owned(), "digest".to_owned())]);
        let file = root.join("index.html");
        std::fs::write(&file, b"test").unwrap();
        check_inventory(&base, &pins).unwrap();
        std::fs::write(root.join("extra.js"), b"extra").unwrap();
        assert!(check_inventory(&base, &pins).is_err());
        std::fs::remove_file(root.join("extra.js")).unwrap();
        std::fs::remove_file(&file).unwrap();
        symlink(&base, &file).unwrap();
        assert!(check_inventory(&base, &pins).is_err());
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn private_backups_reject_shared_folders_and_symlinks() {
        use std::os::unix::fs::{symlink, PermissionsExt};
        let base = std::env::temp_dir().join(format!("hng-state-{}", std::process::id()));
        std::fs::create_dir(&base).unwrap();
        let real = base.join("real");
        private_directory(&real).unwrap();
        assert_eq!(real.metadata().unwrap().permissions().mode() & 0o777, 0o700);
        let link = base.join("link");
        symlink(&real, &link).unwrap();
        assert!(private_directory(&link).is_err());
        std::fs::set_permissions(&real, std::fs::Permissions::from_mode(0o755)).unwrap();
        assert!(private_directory(&real).is_err());
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn remote_report_excludes_opaque_fields() {
        let h = hng_core::remote::Handset {
            state: hng_core::remote::State::Stock,
            token: "0123456789abcdef".repeat(4),
            stock_version: Some("PRIVATE".into()),
            model: "Elite".into(),
        };
        let data = remote_report(Ok(h));
        assert!(data.report.contains("Elite"));
        assert!(!data.report.contains("PRIVATE") && !data.report.contains("0123456789abcdef"));
        assert!(!remote_report(Err("PRIVATE".into()))
            .report
            .contains("PRIVATE"));
    }

    #[test]
    fn report_only_contains_interface_metadata() {
        let check = UsbCheck {
            hubs: 1,
            model: Some(Model::Hub),
            result: CheckResult::HarmonyNg,
            interface: Some(HidInterface {
                number: 1,
                input: 0x81,
                output: None,
            }),
        };
        assert_eq!(report(&check), format!("Harmony-NG Setup {} · Linux {}\nUSB candidates 1 · HarmonyNg\nUSB 046d:c129 · HID 1 · IN 0x81 · SET_REPORT · 64 B", env!("CARGO_PKG_VERSION"), std::env::consts::ARCH));
    }
}
