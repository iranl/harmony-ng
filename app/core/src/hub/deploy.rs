//! The deploy: Harmony-NG's programs, scripts, settings, web UI and icons onto a Hub on the Linux
//! 6.18 system, over SSH.
//!
//! Port of `build/deploy_hub.py` (its full deploy with a hot restart), command for command: a test
//! replays the Python tool's transcript against the same fake Hub
//! (`tests/fixtures/deploy_hub_transcript.py`). The steps:
//!
//! 1. Checks, before anything changes: a MIPS Hub on the 6.18 system; the programs here complete,
//!    built for MIPS, and for the platform of the Hub's root file system; optionally the Hub's
//!    kernel and root file system the same as the images here ([`Request::kernel_check`]).
//! 2. The backup of the Hub's setup ([`crate::hub::config_backup`]).
//! 3. The services stopped; old file names moved, files of older releases removed; the Logitech
//!    setup on the Hub left out when asked ([`StockSetup`]).
//! 4. Each file copied only when its MD5 differs from the Hub's, with room checked first: into
//!    `<file>.new` and moved over the old one, or, short of room, replacing it in place. A copy is
//!    checked with MD5 on the Hub before it replaces anything. The web UI's page goes up only once
//!    every asset is there, and the old assets go only after it.
//! 5. The services started again and found running as new processes.
//!
//! Whatever ends it after the services were stopped, they are started again.
//!
//! The Logitech setup of a stock Hub is brought in with [`crate::hub::stock_setup`] (the port of
//! `tools/migrate_hub_configs.py`), or left out when asked.
//!
//! Not ported (still `build/deploy_hub.py`): the offer to switch a Hub on the stock kernel or with other images (refused here, with the
//! command), building the web UI or the icon archive in a checkout (the files are taken as they
//! are), repacking an icon archive not packed yet (sent as it is), the Wi-Fi fallback of a Pro
//! 2400, `--reboot`, `--webui-only`, `--dry-run`, `--dev-btstack` and `--stage-remote-ota`.
//! Differences: an upload is `cat` over the SSH session, not scp (the stock files are read with
//! `cat` too, and the setup's files go up MD5-checked, `devices.json` last: a setup cut short is
//! brought in again on the next deploy); a release without `www` keeps the
//! Hub's web UI (the Python tool would purge its assets); this computer's login is Ed25519 by
//! construction (the SSH client takes no other key), so only the Hub's `authorized_keys` is
//! checked before a new dropbear goes in.

use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use md5::{Digest, Md5};
use serde::Serialize;
use sha2::Sha256;
use thiserror::Error;

use crate::hub::backup;
use crate::hub::config_backup::{self, ConfigBackup, ConfigBackupError};
use crate::hub::stock_setup;
use crate::hub_ssh::{Remote, SshError};
use crate::output::Output;

/// The programs a deploy needs (one without hub_rf left a Hub without its RF daemon).
pub const REQUIRED_PROGRAMS: [&str; 4] = ["hub_daemon", "hub_rf", "hub_btstack", "hub_util"];
/// Written when a deploy leaves the Logitech setup out, so a later deploy does not bring it in.
pub const STOCK_LEFT_OUT_MARK: &str = "/data/harmony/config/.stock_setup_left_out";

const ELF_MIPS: u16 = 8;
const RUN: Duration = Duration::from_secs(300);
const COPY: Duration = Duration::from_secs(900);
const SERVICES_WAIT: Duration = Duration::from_secs(60);
const EMPTY_SHA256: &str = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
const KERNEL_MARKS: &str = "/tmp/harmony_kernel_incomplete /data/harmony/kernel_retry";

const HASH_PATTERN: &str = "/data/harmony/bin/* /data/harmony/lib/* /data/harmony/* \
                            /data/harmony/config/* /cache/www/* /cache/www/assets/* \
                            /cache/www/assets/themes/* /cache/modules/* /cache/kernel6/busybox \
                            /cache/icons.tar.gz /etc/init.d/rcS.local";

const ED25519_USER_KEY_CHECK: &str = r#"h=$(awk -F: '$1=="root"{print $6}' /etc/passwd 2>/dev/null); f="${h:-/home/root}/.ssh/authorized_keys"; [ -f "$f" ] && grep -v '^[[:blank:]]*#' "$f" | grep -v '^[[:blank:]]*\(ssh-\|ecdsa-\|sk-\)[^[:blank:]]*[[:blank:]]ssh-ed25519 ' | grep -q '^\([[:blank:]]*\([^[:blank:]"]\|"[^"]*"\)\{1,\}[[:blank:]]\)\{0,1\}ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI[A-Za-z0-9+/]\{43\}\( \|$\)' && echo yes || echo no"#;
/// Run on an uploaded dropbearmulti (`$s`) before it replaces the old one: a build that cannot
/// start, or whose scp crashes, would leave the Hub with a broken scp.
const DROPBEAR_SELFTEST: &str = r#"p=/tmp/.scp_probe.$$; echo x > "$p"; "$s" dropbear -V >/dev/null 2>&1 && printf "\0\0\0" | "$s" scp -f "$p" >/dev/null 2>&1; t=$?; rm -f "$p"; if [ "$t" != 0 ]; then rm -f "$s"; echo selftest-failed; exit; fi; "#;
const RECOVERY_AP_CLEANUP: &str = r#"if [ -f /var/run/hub-recovery-ap.pid ]; then _l=$(cat /var/run/hub-recovery-ap.pid 2>/dev/null); [ -n "$_l" ] && kill -9 "$_l" 2>/dev/null; rm -f /var/run/hub-recovery-ap.pid /tmp/hostapd-recovery.conf; killall -9 hub_portal hub_dhcpd hostapd 2>/dev/null; ifconfig ath1 down 2>/dev/null; wlanconfig ath1 destroy 2>/dev/null; fi; rm -f /data/harmony/recovery_ap.sh /data/harmony/scripts/recovery_ap.sh /data/harmony/bin/recovery_ap.sh /data/harmony/recovery_ap.conf /data/harmony/bin/hub_portal /data/harmony/bin/hub_dhcpd /tmp/harmony-recovery.log 2>/dev/null || true"#;
const ED25519_HOST_KEY: &str = r#"k=/etc/dropbear/dropbear_ed25519_host_key; [ -f "$k" ] && [ ! -s "$k" ] && rm -f "$k"; [ -s "$k" ] || /data/harmony/bin/dropbearmulti dropbearkey -t ed25519 -f "$k" >/dev/null 2>&1; /data/harmony/bin/dropbearmulti dropbearkey -y -f "$k" 2>/dev/null | grep '^ssh-ed25519 '"#;
const SPACE_CHECK: &str = r#"mkdir -p '@ddir@' 2>/dev/null; rm -f '@dst@.new' 2>/dev/null; a=$( (/cache/bin/busybox df -k '@ddir@' 2>/dev/null || /tmp/busybox df -k '@ddir@' 2>/dev/null || df -k '@ddir@' 2>/dev/null) | awk 'END { if (NR > 0 && NF >= 3) print $(NF-2), $(NF-4) }' ); o=0; [ -f '@dst@' ] && o=$(ls -l '@dst@' 2>/dev/null | awk '{print int(($5+1023)/1024)}'); echo "${a:-unknown unknown} ${o:-0}""#;
const INSTALL: &str = r#"s='@stage@'; d='@dst@'; m=$(md5sum "$s" 2>/dev/null | cut -d' ' -f1); if [ "$m" != "@local_md5@" ]; then rm -f "$s"; echo staged-mismatch; exit; fi; chmod @perm@ "$s" 2>/dev/null; @selftest@if [ "$s" = "$d.new" ]; then mv -f "$s" "$d" && echo ok || echo move-failed; exit; fi; rm -f "$d"; cp "$s" "$d" 2>/dev/null; m=$(md5sum "$d" 2>/dev/null | cut -d' ' -f1); if [ "$m" = "@local_md5@" ]; then chmod @perm@ "$d" 2>/dev/null; rm -f "$s"; echo ok; else rm -f "$d"; echo copy-failed; fi"#;
const SERVICES: &str = "hub_daemon hub_rf hub_btstack";
/// chmod skips links: busybox and dropbearmulti in bin/ link into the 6.18 root file system, and
/// a chmod through them copies the whole program into the overlay.
pub(crate) const RESTART: &str = r#"for f in /data/harmony/bin/* /data/harmony/*.sh; do [ -L "$f" ] || chmod +x "$f" 2>/dev/null; done; mkdir -p /data/harmony/scripts 2>/dev/null || true; ln -sf /data/harmony/init.sh /data/harmony/scripts/init.sh 2>/dev/null || true; rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true; /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true; rm -f /tmp/harmony_stop 2>/dev/null || true; if [ -x /data/harmony/init.sh ]; then /data/harmony/init.sh restart >/dev/null 2>&1 & fi"#;
const HAS_DF: &str = "test -x /cache/bin/busybox && /cache/bin/busybox df -k / >/dev/null 2>&1 || type df >/dev/null 2>&1";
const SAVE_RCS: &str = r#"mkdir -p /data/stock_backup; if [ -f /etc/init.d/rcS.local ] && [ ! -f /data/stock_backup/rcS.local.orig ]; then   if ! grep -q 'elite' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'remote_' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'codex' /etc/init.d/rcS.local 2>/dev/null && ! grep -q 'harmony' /etc/init.d/rcS.local 2>/dev/null; then     cp -f /etc/init.d/rcS.local /data/stock_backup/rcS.local.orig;     echo '[+] Saved /etc/init.d/rcS.local to /data/stock_backup/rcS.local.orig';   fi; fi"#;
pub(crate) const STOP: &str = r#"touch /tmp/harmony_stop 2>/dev/null || true; if [ -x /data/harmony/init.sh ]; then /data/harmony/init.sh stop; elif [ -x /data/harmony/scripts/init.sh ]; then /data/harmony/scripts/init.sh stop; else killall -15 hub_rf 2>/dev/null || true; sleep 1; killall -9 hub_rf hub_daemon hub_btstack hal luaworks luadraws lua 2>/dev/null || true; fi; for _p in $(ps | grep '/data/codex/' | sed 's/^[ ]*//' | cut -d' ' -f1 2>/dev/null); do [ -n "$_p" ] && [ "$_p" != "$$" ] && kill -9 "$_p" 2>/dev/null || true; done; for _p in $(ps | grep 'init\.sh' | sed 's/^[ ]*//' | cut -d' ' -f1 2>/dev/null); do [ -n "$_p" ] && [ "$_p" != "$$" ] && kill -9 "$_p" 2>/dev/null || true; done; /cache/bin/sync 2>/dev/null || sync 2>/dev/null || true"#;
const MIGRATE_PATHS: &str = r#"if [ -d /data/codex ] && [ ! -L /data/codex ]; then   if [ ! -d /data/harmony ]; then mv /data/codex /data/harmony 2>/dev/null || true;   else cp -rn /data/codex/* /data/harmony/ 2>/dev/null || true; rm -rf /data/codex 2>/dev/null || true; fi; fi; rm -f /data/codex /data/codex_p 2>/dev/null || true; [ -f /data/harmony/mqtt_config.json ] && [ ! -f /data/harmony/mqtt.json ] && mv -f /data/harmony/mqtt_config.json /data/harmony/mqtt.json 2>/dev/null || true; [ -f /data/harmony/elite_remote_map.json ] && [ ! -f /data/harmony/remote_slot1_map.json ] && mv -f /data/harmony/elite_remote_map.json /data/harmony/remote_slot1_map.json 2>/dev/null || true; [ -f /data/harmony/bt_devices.json ] && [ ! -f /data/harmony/bt-devices.json ] && mv -f /data/harmony/bt_devices.json /data/harmony/bt-devices.json 2>/dev/null || true; rm -rf /data/codex-backups /data/codexmqtt /data/harmony-backups /cache/crashlog-*.json 2>/dev/null; rm -f /data/harmony/mqtt_config.json /data/harmony/elite_remote_map.json /data/harmony/bt_devices.json /data/devices.json /data/activities.json /data/harmony/devices.json /data/harmony/config/.imported /data/remote_ui.ota.gz /data/remote_ui.version 2>/dev/null || true; rm -f /cache/codex_*.ota.gz /cache/codex_*.ota /cache/*.new /cache/*/*.new /data/harmony/*.new /data/harmony/*/*.new /data/rf_pair_test /data/test_hub_tx /data/codex_rf /data/hub_rf /data/harmony/bin/codex_* /cache/bin/codex_* /var/run/codex_* 2>/dev/null || true; mkdir -p /data/harmony/bin /data/harmony/www/assets /data/harmony/config /data/harmony/custom_icons; if [ -x /data/dropbearmulti ] && [ ! -s /data/harmony/bin/dropbearmulti ]; then cp -p /data/dropbearmulti /data/harmony/bin/dropbearmulti 2>/dev/null || true; fi; _dbm=""; [ -s /data/harmony/bin/dropbearmulti ] && [ -x /data/harmony/bin/dropbearmulti ] && _dbm=/data/harmony/bin/dropbearmulti; [ -z "$_dbm" ] && [ -s /data/dropbearmulti ] && [ -x /data/dropbearmulti ] && _dbm=/data/dropbearmulti; if [ -n "$_dbm" ]; then   if [ "$_dbm" = "/data/harmony/bin/dropbearmulti" ]; then     _harm_m=$(md5sum /data/harmony/bin/dropbearmulti 2>/dev/null | awk '{print $1}'); _data_m=$(md5sum /data/dropbearmulti 2>/dev/null | awk '{print $1}');     if [ -n "$_harm_m" ] && [ "$_harm_m" = "$_data_m" ]; then rm -f /data/dropbearmulti /usr/sbin/dropbearmulti 2>/dev/null || true; fi;     for _a in dropbear dropbearkey scp; do [ -f /data/harmony/bin/$_a ] && [ ! -L /data/harmony/bin/$_a ] && rm -f /data/harmony/bin/$_a 2>/dev/null; ln -sf /data/harmony/bin/dropbearmulti /data/harmony/bin/$_a 2>/dev/null || true; done;   fi;   for _a in dropbearkey scp; do ln -sf "$_dbm" /usr/sbin/$_a 2>/dev/null || true; done; fi"#;
const DROPBEAR_LINKS: &str = r#"for _a in dropbear dropbearkey scp; do   [ -f /data/harmony/bin/$_a ] && [ ! -L /data/harmony/bin/$_a ] && rm -f /data/harmony/bin/$_a 2>/dev/null;   ln -sf /data/harmony/bin/dropbearmulti /data/harmony/bin/$_a 2>/dev/null || true; done; for _a in dropbearkey scp; do   ln -sf /data/harmony/bin/dropbearmulti /usr/sbin/$_a 2>/dev/null || true; done; for _l in /data/harmony/bin/dbclient /usr/sbin/dbclient; do [ -L $_l ] && rm -f $_l; done; _harm_m=$(md5sum /data/harmony/bin/dropbearmulti 2>/dev/null | awk '{print $1}'); if [ "$_harm_m" = "@dropbear_md5@" ]; then   rm -f /data/dropbearmulti /usr/sbin/dropbearmulti 2>/dev/null || true; fi"#;
const UTIL_LINKS: &str = r#"for _app in hub_sntp hub_usbwifi; do   [ -f /data/harmony/bin/$_app ] && [ ! -L /data/harmony/bin/$_app ] && rm -f /data/harmony/bin/$_app 2>/dev/null;   ln -sf /data/harmony/bin/hub_util /data/harmony/bin/$_app 2>/dev/null || true; done; rm -f /data/harmony/bin/hub_sync /data/harmony/bin/sync /cache/bin/sync /data/harmony/bin/mknod /data/harmony/bin/register_ehci /data/harmony/bin/eth_fix 2>/dev/null || true"#;
const BUSYBOX_LINKS: &str = r#"ln -sf /cache/bin/busybox /data/harmony/bin/busybox 2>/dev/null; bb=/cache/bin/busybox; for _l in /usr/bin/* /cache/bin/*; do [ -L "$_l" ] && [ "$($bb readlink "$_l" 2>/dev/null)" = "$bb" ] && rm -f "$_l" 2>/dev/null || true; done; $bb --install -s /cache/bin 2>/dev/null || true; mkdir -p /etc/profile.d 2>/dev/null; echo 'export PATH=/cache/bin:/data/harmony/bin:$PATH' > /etc/profile.d/00-harmony.sh 2>/dev/null; chmod 644 /etc/profile.d/00-harmony.sh 2>/dev/null || true"#;
const PROFILES: &str = r#"for prof in /root/.profile /home/root/.profile; do mkdir -p "$(dirname "$prof")" 2>/dev/null; printf "BB_PATH=\"\"
[ -x /cache/bin/busybox ] && BB_PATH=/cache/bin/busybox
[ -x /cache/busybox ] && BB_PATH=/cache/busybox
if [ -t 0 ] && [ -n \"\$BB_PATH\" ] && [ -z \"\$BB_EXTENDED\" ]; then
  export BB_EXTENDED=1
  export PATH=/cache/bin:/data/harmony/bin:\$PATH
  exec \"\$BB_PATH\" sh -l
fi
export PATH=/cache/bin:/data/harmony/bin:\$PATH
" > "$prof"; chmod 644 "$prof" 2>/dev/null || true; done"#;
const SKIN: &str = r#"cur=$(cat /data/harmony/skin 2>/dev/null); skin=$(/data/harmony/bin/hub_util mfg skin 2>/dev/null); [ -n "$skin" ] || skin=$(/usr/lib/kernel6/bin/hub_util mfg skin 2>/dev/null); [ -n "$skin" ] || skin=$cur; if [ -n "$skin" ] && [ "$cur" != "$skin" ]; then echo "$skin" > /data/harmony/skin; fi; echo "$skin""#;
const HAS_WIFI_FALLBACK: &str =
    "grep -q '^[[:space:]]*network={' /etc/wpa_supplicant.conf 2>/dev/null && echo 1 || echo 0";
const OTA_CLEANUP: &str = "rm -f /data/harmony/remote_ui.ota.gz /cache/remote_ui.ota.gz /data/harmony/elite_ui.ota.gz /cache/elite_ui.ota.gz /data/harmony/elite_ui.version 2>/dev/null || true; cmp -s /data/harmony/VERSION /data/harmony/remote_ui.version || cp -f /data/harmony/VERSION /data/harmony/remote_ui.version 2>/dev/null || true";
const WWW_LINK: &str = "mkdir -p /cache/www/assets 2>/dev/null; rm -rf /cache/www/assets/icons 2>/dev/null; if [ -d /data/harmony/www ] && [ ! -L /data/harmony/www ]; then rm -rf /data/harmony/www 2>/dev/null; fi; mkdir -p /data/harmony 2>/dev/null; [ -L /data/harmony/www ] || ln -sfn /cache/www /data/harmony/www 2>/dev/null";
const ICONS_LINK: &str = "if [ -f /data/harmony/icons.tar.gz ] && [ ! -L /data/harmony/icons.tar.gz ]; then rm -f /data/harmony/icons.tar.gz 2>/dev/null; fi; [ -L /data/harmony/icons.tar.gz ] || ln -sf /cache/icons.tar.gz /data/harmony/icons.tar.gz 2>/dev/null";
const LIST_ASSETS: &str =
    r#"for f in /cache/www/assets/*; do [ -f "$f" ] && echo "${f##*/}"; done; true"#;

/// Where a Harmony-NG folder keeps what the deploy sends.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Layout {
    /// A release: `bin`, `www`, `scripts`, `config`, `icons.tar.gz` at the top.
    Release,
    /// A git checkout: `payload/…`, `build/icons.tar.gz`, `build/output/platform`.
    Checkout,
}

/// The files of a deploy, from a Harmony-NG folder.
#[derive(Debug, Clone)]
pub struct Payload {
    pub folder: PathBuf,
    pub layout: Layout,
    pub bin: PathBuf,
    pub www: PathBuf,
    pub scripts: PathBuf,
    pub config: PathBuf,
    pub version: PathBuf,
    pub icons: PathBuf,
    /// Names the platform the programs are built for (`payload/source/ota_source.h`).
    pub platform: PathBuf,
    /// The kernel and root file system images, for [`Request::kernel_check`].
    pub kernel6: PathBuf,
}

impl Payload {
    /// The files of the Harmony-NG folder `folder` (a release, or a checkout with `payload`).
    pub fn in_folder(folder: &Path) -> Self {
        let f = folder.to_owned();
        if folder.join("bin").is_dir() && !folder.join("payload").is_dir() {
            Self {
                layout: Layout::Release,
                bin: f.join("bin"),
                www: f.join("www"),
                scripts: f.join("scripts"),
                config: f.join("config"),
                version: f.join("VERSION"),
                icons: f.join("icons.tar.gz"),
                platform: f.join("bin").join("platform"),
                kernel6: f.join("kernel6"),
                folder: f,
            }
        } else {
            let payload = f.join("payload");
            Self {
                layout: Layout::Checkout,
                bin: payload.join("bin"),
                www: payload.join("www"),
                scripts: payload.join("scripts"),
                config: payload.join("config"),
                version: f.join("VERSION"),
                icons: f.join("build").join("icons.tar.gz"),
                platform: f.join("build").join("output").join("platform"),
                kernel6: f.join("build").join("output").join("kernel6"),
                folder: f,
            }
        }
    }

    /// The programs a deploy needs that are not here.
    pub fn missing(&self) -> Vec<String> {
        REQUIRED_PROGRAMS
            .iter()
            .filter(|p| !self.bin.join(p).is_file())
            .map(|p| (*p).to_owned())
            .collect()
    }

    /// Programs here not built for the Hub (MIPS).
    pub fn not_for_the_hub(&self) -> Vec<String> {
        sorted_files(&self.bin)
            .into_iter()
            .filter(|p| elf_machine(p).is_some_and(|m| m != ELF_MIPS))
            .map(|p| name_of(&p))
            .collect()
    }

    /// The platform the programs are built for; empty when the folder names none.
    pub fn platform(&self) -> String {
        match fs::read_to_string(&self.platform) {
            Ok(s) => s.trim().to_owned(),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound && self.legacy_v4_bundle() => {
                "v4".to_owned()
            }
            Err(_) => String::new(),
        }
    }

    // iranl/harmony-ng v4.0.0 prerelease declares DEPLOY_PLATFORM = "v4" in
    // deploy_hub.py instead of shipping bin/platform. Never infer ABI from VERSION.
    // Fingerprint generated from harmony-hub-v4.0.0.zip (SHA-256
    // 818d31f11fca6e11204092167288cf814e53277418f48152cbbb4adf9a2f7464).
    fn legacy_v4_bundle(&self) -> bool {
        if self.layout != Layout::Release || self.version().as_deref() != Some("4.0.0") {
            return false;
        }
        let mut digest = Sha256::new();
        let inputs = [
            "deploy_hub.py",
            "kernel6/harmony-hub-flash.uImage",
            "kernel6/harmony-hub-rootfs.sqfs",
            "kernel6/static/hub_util",
            "tools/bin/busybox",
        ];
        for path in inputs
            .into_iter()
            .map(|path| self.folder.join(path))
            .chain(sorted_files(&self.bin))
        {
            let Ok(data) = fs::read(&path) else {
                return false;
            };
            let Ok(relative) = path.strip_prefix(&self.folder) else {
                return false;
            };
            digest.update(relative.to_string_lossy().replace('\\', "/").as_bytes());
            digest.update([0]);
            digest.update(Sha256::digest(data));
        }
        hex(&digest.finalize())
            == "93b665ffba8b97499ecfb89104d1baaac8fa733c1b3f30bc56fa78eef627b8c9"
    }

    /// The release's version (VERSION), when there is one.
    pub fn version(&self) -> Option<String> {
        fs::read_to_string(&self.version)
            .ok()
            .map(|s| s.trim().to_owned())
            .filter(|s| !s.is_empty())
    }

    /// Shared libraries for plugins (libbearssl.so.0): `bin/lib*.so*` of a release,
    /// `payload/lib/*` of a checkout.
    fn libs(&self) -> Vec<PathBuf> {
        match self.layout {
            Layout::Release => sorted_files(&self.bin)
                .into_iter()
                .filter(|p| {
                    let n = name_of(p);
                    n.starts_with("lib") && n.contains(".so")
                })
                .collect(),
            Layout::Checkout => sorted_files(&self.folder.join("payload").join("lib")),
        }
    }

    /// The static BusyBox for `/cache/kernel6`: `bin/busybox`, else `tools/bin/busybox`.
    fn rescue_busybox(&self) -> Option<PathBuf> {
        [
            self.bin.join("busybox"),
            self.folder.join("tools").join("bin").join("busybox"),
        ]
        .into_iter()
        .find(|p| p.is_file())
    }
}

/// What to do with the Logitech setup already on a Hub without a Harmony-NG setup yet.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum StockSetup {
    /// Bring it in (the default), unless an earlier deploy left it out.
    Keep,
    /// Leave it out, now and in later deploys (a second-hand Hub).
    StartFresh,
    /// Bring it in after an earlier [`StockSetup::StartFresh`].
    Import,
}

/// What became of the Logitech setup.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "stock_setup", rename_all = "snake_case")]
pub enum StockOutcome {
    /// The Hub has no Logitech setup.
    None,
    /// The Hub has a Harmony-NG setup, which it keeps.
    HasSetup,
    /// Left out now (start fresh); its activities, by name.
    LeftOut { activities: Vec<String> },
    /// An earlier deploy left it out.
    LeftOutBefore,
    /// Brought in: its activities by name, the devices and activities imported, and what could
    /// not be brought in as it was.
    BroughtIn {
        activities: Vec<String>,
        devices: usize,
        imported_activities: usize,
        warnings: Vec<String>,
    },
    /// Not brought in: its stock files cannot be read (the Hub runs Harmony-NG without it).
    NotBroughtIn {
        activities: Vec<String>,
        reason: String,
    },
}

/// What a deploy is asked to do.
#[derive(Debug, Clone)]
pub struct Request {
    /// The folder for the backup before the deploy; `None` deploys without one.
    pub backups: Option<PathBuf>,
    pub stock_setup: StockSetup,
    /// Compare the Hub's kernel and root file system with the images here first, and stop when
    /// they differ (right after the switch they are the same: no need).
    pub kernel_check: bool,
    /// Where the Hub's Ed25519 host key is recorded when a new SSH server goes in.
    pub known_hosts: Option<PathBuf>,
}

/// What the deploy is doing, for a progress line.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Stage {
    Checking,
    BackingUp { bytes: u64 },
    Stopping,
    Sending { file: String, sent: u64, total: u64 },
    Restarting,
}

/// A deploy done.
#[derive(Debug, Clone, Serialize)]
pub struct Deployed {
    pub host: String,
    pub version: Option<String>,
    /// The Hub's services, running again.
    pub pids: String,
    pub backup: Option<ConfigBackup>,
    /// Files copied, and files the Hub had already.
    pub sent: usize,
    pub unchanged: usize,
    #[serde(flatten)]
    pub stock_setup: StockOutcome,
    pub notes: Vec<String>,
}

impl Output for Deployed {
    fn render_text(&self) -> String {
        let mut text = format!(
            "Harmony-NG{} deployed to {}: {} files copied, {} the same already. Services \
             running (PIDs: {}).",
            self.version
                .as_ref()
                .map(|v| format!(" {v}"))
                .unwrap_or_default(),
            self.host,
            self.sent,
            self.unchanged,
            self.pids
        );
        if let Some(b) = &self.backup {
            text.push_str(&format!("\nBackup: {}", b.rolling.display()));
        }
        match &self.stock_setup {
            StockOutcome::LeftOut { activities } => text.push_str(&format!(
                "\nThe Logitech setup on the Hub was left out (activities: {}). To bring it in \
                 later, deploy again with --import-stock-setup.",
                shown(activities)
            )),
            StockOutcome::BroughtIn {
                activities,
                devices,
                warnings,
                ..
            } => {
                text.push_str(&format!(
                    "\nThe Logitech setup on the Hub was brought in: {devices} devices, \
                     activities {}.",
                    shown(activities)
                ));
                if !warnings.is_empty() {
                    text.push_str(&format!(
                        "\n{} parts of it could not be brought in as they were:",
                        warnings.len()
                    ));
                    for w in warnings {
                        text.push_str(&format!("\n  {w}"));
                    }
                }
            }
            StockOutcome::NotBroughtIn { activities, reason } => text.push_str(&format!(
                "\nThe Logitech setup on the Hub (activities: {}) could not be brought in: \
                 {reason}. Harmony-NG runs without it: add the devices in its web UI.",
                shown(activities)
            )),
            StockOutcome::LeftOutBefore => text.push_str(
                "\nThe Logitech setup on the Hub stays left out (an earlier deploy started fresh).",
            ),
            StockOutcome::None | StockOutcome::HasSetup => {}
        }
        for note in &self.notes {
            text.push_str(&format!("\nNote: {note}"));
        }
        text
    }
}

fn shown(activities: &[String]) -> String {
    if activities.is_empty() {
        "none".to_owned()
    } else {
        activities.join(", ")
    }
}

/// How the services stood after a deploy that ended early.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Restarted {
    /// Running again, with the files deployed so far.
    Running(String),
    /// The Hub no longer answers over SSH.
    Unreachable,
    NotRunning,
}

/// Why the deploy stopped. Each says what was changed and what to do.
#[derive(Debug, Error)]
pub enum DeployError {
    #[error(transparent)]
    Ssh(#[from] SshError),

    #[error(
        "{host} is not a Harmony Hub (uname -m: {machine}). Nothing was changed. For the remote \
         use remote/deploy_remote.py"
    )]
    NotAHub { host: String, machine: String },

    #[error(
        "{host} runs the stock kernel ({kernel}): Harmony-NG needs the Linux 6.18 system. \
         Nothing was changed. Switch the Hub first (hng hub system {host} --yes)"
    )]
    NotSwitched { host: String, kernel: String },

    #[error(
        "Hub programs missing in {}: {}. Nothing was changed. {}",
        folder.display(), missing.join(", "), hint(*layout)
    )]
    Files {
        folder: PathBuf,
        layout: Layout,
        missing: Vec<String>,
    },

    #[error("not built for the Hub (MIPS) in {}: {}. Nothing was changed", folder.display(), names.join(", "))]
    NotForTheHub { folder: PathBuf, names: Vec<String> },

    #[error(
        "the programs here name no platform ({}): rebuild them, or use a newer release. Nothing \
         was changed", file.display()
    )]
    NoPlatform { file: PathBuf },

    #[error("the Hub's root file system platform could not be read. Nothing was changed. Run the deploy again")]
    PlatformUnread,

    #[error(
        "the Hub's root file system is for platform {hub}, these programs are for {here}: their \
         C library differs and the Hub would start no Harmony-NG service. Nothing was changed. \
         Deploy a build for {hub}, or write this build's system images first \
         (tools/install_kernel6.py <hub> --files {})", images.display()
    )]
    PlatformDiffers {
        hub: String,
        here: String,
        images: PathBuf,
    },

    #[error(
        "the Hub's 6.18 system differs from {}: {}. Nothing was changed. To write these images: \
         tools/install_kernel6.py <hub> --files {}. To deploy on the Hub's system as it is: \
         --skip-kernel-check", images.display(), differences.join("; "), images.display()
    )]
    SystemDiffers {
        images: PathBuf,
        differences: Vec<String>,
    },

    #[error("no backup of the Hub was made, so nothing was deployed: {0}. Fix that, or deploy without a backup (--no-backup)")]
    Backup(ConfigBackupError),

    #[error("{}: {error}", path.display())]
    Local {
        path: PathBuf,
        error: std::io::Error,
    },

    #[error("{host}: files copied, but {}", not_back(*unreachable, host))]
    ServicesNotBack { host: String, unreachable: bool },

    #[error(
        "these files were not deployed (the Hub keeps its old copies, except as said for the web \
         UI): {}", files.join(", ")
    )]
    NotAllDeployed { files: Vec<String> },

    #[error("{reason}. {}", restarted_text(services, host))]
    EndedEarly {
        reason: Box<DeployError>,
        host: String,
        services: Restarted,
    },
}

impl DeployError {
    /// Whether anything on the Hub may have changed.
    pub fn hub_changed(&self) -> bool {
        !matches!(
            self,
            Self::NotAHub { .. }
                | Self::NotSwitched { .. }
                | Self::Files { .. }
                | Self::NotForTheHub { .. }
                | Self::NoPlatform { .. }
                | Self::PlatformUnread
                | Self::PlatformDiffers { .. }
                | Self::SystemDiffers { .. }
                | Self::Backup(_)
        )
    }
}

fn hint(layout: Layout) -> &'static str {
    match layout {
        Layout::Release => "The release is incomplete: download it again.",
        Layout::Checkout => "Build the Hub programs with ./build/compile_all.sh first.",
    }
}

fn not_back(unreachable: bool, host: &str) -> String {
    if unreachable {
        format!(
            "the Hub no longer answers over SSH ({host}). Check that it is powered and on the \
             network; if it stays unreachable, unplug it and plug it in again"
        )
    } else {
        "hub_daemon did not start again within 60 s of the restart. Check \
         /tmp/harmony-init.log on the Hub"
            .to_owned()
    }
}

fn restarted_text(services: &Restarted, host: &str) -> String {
    match services {
        Restarted::Running(pids) => format!(
            "The Hub's services are running again (PIDs: {pids}), with the files deployed so far"
        ),
        Restarted::Unreachable => format!(
            "The Hub's services are not confirmed: {}",
            not_back(true, host)
        ),
        Restarted::NotRunning => format!(
            "The Hub's services are NOT running. Start them with: ssh root@{host} \
             /data/harmony/init.sh start"
        ),
    }
}

/// Deploys `payload` to the Hub. `sleep` waits between the checks for the restarted services.
pub fn deploy(
    remote: &mut dyn Remote,
    payload: &Payload,
    request: &Request,
    sleep: &mut dyn FnMut(Duration),
    progress: &mut dyn FnMut(Stage),
) -> Result<Deployed, DeployError> {
    let mut run = Deploy {
        hub: remote,
        payload,
        request,
        sleep,
        progress,
        failures: Vec::new(),
        hashes: HashMap::new(),
        staged_busybox: false,
        services_stopped: false,
        sent: 0,
        unchanged: 0,
        notes: Vec::new(),
    };
    let result = run.deploy();
    if run.staged_busybox {
        let _ = run
            .hub
            .exec("rm -f /tmp/busybox 2>/dev/null || true", b"", RUN);
    }
    match result {
        Err(reason) if run.services_stopped => {
            let _ = run.hub.exec(RESTART, b"", RUN);
            let services = match run.wait_for_services(&[]) {
                (Some(pids), _) => Restarted::Running(pids),
                (None, true) => Restarted::Unreachable,
                (None, false) => Restarted::NotRunning,
            };
            Err(DeployError::EndedEarly {
                reason: Box::new(reason),
                host: run.hub.host().to_owned(),
                services,
            })
        }
        other => other,
    }
}

struct Deploy<'a> {
    hub: &'a mut dyn Remote,
    payload: &'a Payload,
    request: &'a Request,
    sleep: &'a mut dyn FnMut(Duration),
    progress: &'a mut dyn FnMut(Stage),
    failures: Vec<String>,
    hashes: HashMap<String, String>,
    staged_busybox: bool,
    services_stopped: bool,
    sent: usize,
    unchanged: usize,
    notes: Vec<String>,
}

impl Deploy<'_> {
    /// A command; its answer (the Python tool's `run_ssh`, which never raises).
    fn sh(&mut self, command: &str) -> Result<crate::hub_ssh::Output, DeployError> {
        Ok(self.hub.exec(command, b"", RUN)?)
    }

    fn sh_text(&mut self, command: &str) -> Result<String, DeployError> {
        Ok(self.sh(command)?.stdout_text())
    }

    fn deploy(&mut self) -> Result<Deployed, DeployError> {
        (self.progress)(Stage::Checking);
        let host = self.hub.host().to_owned();
        let probe = self.sh("uname -m")?;
        let machine = probe.stdout_text().trim().to_owned();
        if !probe.success() || !machine.starts_with("mips") {
            return Err(DeployError::NotAHub {
                host,
                machine: if machine.is_empty() {
                    "no answer".to_owned()
                } else {
                    machine
                },
            });
        }
        let kernel = self.sh_text("uname -r")?.trim().to_owned();
        if !kernel.contains("harmony") {
            return Err(DeployError::NotSwitched {
                host,
                kernel: if kernel.is_empty() {
                    "no answer".to_owned()
                } else {
                    kernel
                },
            });
        }
        let p = self.payload;
        let missing = p.missing();
        if !missing.is_empty() {
            return Err(DeployError::Files {
                folder: p.bin.clone(),
                layout: p.layout,
                missing,
            });
        }
        let wrong = p.not_for_the_hub();
        if !wrong.is_empty() {
            return Err(DeployError::NotForTheHub {
                folder: p.bin.clone(),
                names: wrong,
            });
        }
        if self.request.kernel_check {
            self.check_system()?;
        }
        let here = p.platform();
        if here.is_empty() {
            return Err(DeployError::NoPlatform {
                file: p.platform.clone(),
            });
        }
        let rom = self.sh("cat /rom/etc/harmony/platform 2>/dev/null || echo v4")?;
        if !rom.success() {
            return Err(DeployError::PlatformUnread);
        }
        let mut hub_platform = rom.stdout_text().trim().to_owned();
        if hub_platform.is_empty() {
            hub_platform = "v4".to_owned();
        }
        if hub_platform != here {
            return Err(DeployError::PlatformDiffers {
                hub: hub_platform,
                here,
                images: p.kernel6.clone(),
            });
        }
        if !self.sh(HAS_DF)?.success() {
            self.stage_busybox()?;
        }

        let backup = match &self.request.backups {
            Some(dir) => {
                let request = config_backup::Request {
                    dir: dir.clone(),
                    busybox: backup::find_stock_busybox(Some(&p.folder)),
                };
                let progress = &mut *self.progress;
                Some(
                    config_backup::back_up(self.hub, &request, &mut |bytes| {
                        progress(Stage::BackingUp { bytes })
                    })
                    .map_err(DeployError::Backup)?,
                )
            }
            None => {
                self.notes
                    .push("deployed without a backup of the Hub".to_owned());
                None
            }
        };

        self.sh(SAVE_RCS)?;
        (self.progress)(Stage::Stopping);
        self.services_stopped = true;
        self.sh(STOP)?;
        self.sh(MIGRATE_PATHS)?;
        self.sh(RECOVERY_AP_CLEANUP)?;
        let stock_setup = self.stock_setup()?;
        self.query_hashes(HASH_PATTERN)?;

        self.dropbear()?;
        let bin = p.bin.clone();
        self.send_if_changed(
            &bin.join("hub_util"),
            "/data/harmony/bin/hub_util",
            "755",
            "",
        )?;
        self.sh(UTIL_LINKS)?;
        for program in ["hub_daemon", "hub_fetch", "hub_rf", "hub_btstack"] {
            let src = bin.join(program);
            if src.is_file() {
                self.send_if_changed(&src, &format!("/data/harmony/bin/{program}"), "755", "")?;
            }
        }
        if let Some(busybox) = p.rescue_busybox() {
            self.sh("mkdir -p /cache/kernel6 2>/dev/null")?;
            self.send_if_changed(&busybox, "/cache/kernel6/busybox", "755", "")?;
            self.sh(BUSYBOX_LINKS)?;
        }
        self.sh(PROFILES)?;
        if p.scripts.is_dir() {
            for script in sorted_files(&p.scripts) {
                let dst = format!("/data/harmony/{}", name_of(&script));
                self.send_if_changed(&script, &dst, "755", "")?;
            }
            self.sh("sh /data/harmony/update.sh cleanup >/dev/null 2>&1 || true")?;
        }
        if p.version.is_file() {
            self.send_if_changed(&p.version, "/data/harmony/VERSION", "644", "")?;
        }
        let platform = p.platform();
        self.sh(&format!(
            "[ \"$(cat /data/harmony/platform 2>/dev/null)\" = {platform} ] || echo {platform} > \
             /data/harmony/platform"
        ))?;
        let skin = self.sh_text(SKIN)?;
        if skin.trim().lines().last().map(str::trim) == Some("115")
            && self.sh_text(HAS_WIFI_FALLBACK)?.trim() != "1"
        {
            self.notes.push(
                "this Harmony Pro 2400 has no Wi-Fi fallback in /etc/wpa_supplicant.conf: set one \
                 with deploy_hub.py --wifi-ssid and --wifi-pass, or keep it on Ethernet"
                    .to_owned(),
            );
        }
        self.sh(OTA_CLEANUP)?;
        self.sh("rm -f /tmp/remote_ui.ota.gz /tmp/remote_manifest.json 2>/dev/null || true")?;
        if p.config.is_dir() {
            self.sh("mkdir -p /data/harmony/config 2>/dev/null || true")?;
            for file in sorted_files(&p.config) {
                let name = name_of(&file);
                self.send_if_changed(&file, &format!("/data/harmony/config/{name}"), "644", "")?;
                if name == "cacert.pem" {
                    self.sh("ln -sf /data/harmony/config/cacert.pem /data/harmony/cacert.pem 2>/dev/null || true")?;
                }
            }
        }
        let libs = p.libs();
        if !libs.is_empty() {
            self.sh("mkdir -p /data/harmony/lib 2>/dev/null")?;
            for lib in libs {
                let dst = format!("/data/harmony/lib/{}", name_of(&lib));
                self.send_if_changed(&lib, &dst, "755", "")?;
            }
        }
        let rcs = p.scripts.join("rcS.local");
        if rcs.is_file() {
            self.send_if_changed(&rcs, "/etc/init.d/rcS.local", "755", "")?;
        }

        self.sh(WWW_LINK)?;
        if p.www.is_dir() {
            self.web_ui()?;
        } else {
            self.notes.push(format!(
                "no web UI in {}: the Hub keeps its own",
                p.www.display()
            ));
        }
        if p.icons.is_file() {
            if !icons_packed(&p.icons) {
                self.notes.push(format!(
                    "{} is not packed for the Hub (tools/icon_pack.py): sent as it is, the Hub \
                     unpacks it into RAM",
                    p.icons.display()
                ));
            }
            let icons = p.icons.clone();
            self.send_if_changed(&icons, "/cache/icons.tar.gz", "644", "")?;
            self.sh(ICONS_LINK)?;
        } else {
            self.notes.push(
                "no icon archive (icons.tar.gz): the Hub's icons are left as they are, and the web \
                 UI shows plain ones where it has none"
                    .to_owned(),
            );
        }
        self.sh("chmod 755 /cache/www /cache/www/assets 2>/dev/null || true")?;

        (self.progress)(Stage::Restarting);
        let old: Vec<String> = self.service_pids()?;
        self.services_stopped = false;
        self.sh(RESTART)?;
        let pids = match self.wait_for_services(&old) {
            (Some(pids), _) => pids,
            (None, unreachable) => {
                return Err(DeployError::ServicesNotBack { host, unreachable });
            }
        };
        if !self.failures.is_empty() {
            return Err(DeployError::NotAllDeployed {
                files: std::mem::take(&mut self.failures),
            });
        }
        Ok(Deployed {
            host,
            version: p.version(),
            pids,
            backup,
            sent: self.sent,
            unchanged: self.unchanged,
            stock_setup,
            notes: std::mem::take(&mut self.notes),
        })
    }

    /// The Hub's kernel and root file system against the images here, read from the flash.
    fn check_system(&mut self) -> Result<(), DeployError> {
        let folder = self.payload.kernel6.clone();
        let flash = folder.join("harmony-hub-flash.uImage");
        let rootfs = folder.join("harmony-hub-rootfs.sqfs");
        let (Ok(k), Ok(r)) = (fs::read(&flash), fs::read(&rootfs)) else {
            return Ok(());
        };
        let out = self.sh_text(&hub_images_cmd(k.len(), r.len()))?;
        let (marked, hub_k, hub_r) = parse_hub_images(&out);
        if hub_k.is_empty() || hub_r.is_empty() {
            self.notes.push(format!(
                "the Hub's kernel and root file system could not be checked against {}",
                folder.display()
            ));
            return Ok(());
        }
        let (here_k, here_r) = (sha256_hex(&k), sha256_hex(&r));
        let mut differences = Vec::new();
        if marked {
            differences.push(
                "a kernel write mark is set (a write did not finish, or one is to be retried)"
                    .to_owned(),
            );
        }
        if hub_k != here_k {
            differences.push(format!(
                "kernel: here {}, Hub {}",
                &here_k[..12],
                &hub_k[..12]
            ));
        }
        if hub_r != here_r {
            differences.push(format!(
                "root file system: here {}, Hub {}",
                &here_r[..12],
                &hub_r[..12]
            ));
        }
        if differences.is_empty() {
            Ok(())
        } else {
            Err(DeployError::SystemDiffers {
                images: folder,
                differences,
            })
        }
    }

    /// A BusyBox in RAM for the room checks, when the Hub has no df.
    fn stage_busybox(&mut self) -> Result<(), DeployError> {
        let Ok(bytes) = fs::read(self.payload.bin.join("busybox")) else {
            return Ok(());
        };
        let out = self
            .hub
            .exec("cat > /tmp/busybox && chmod 755 /tmp/busybox", &bytes, RUN)?;
        if out.success() {
            self.staged_busybox = true;
        } else {
            self.sh("rm -f /tmp/busybox 2>/dev/null || true")?;
        }
        Ok(())
    }

    /// Leaves the Logitech setup out when asked, or says it is to be brought in.
    fn stock_setup(&mut self) -> Result<StockOutcome, DeployError> {
        let yes = |s: String| s.trim() == "1";
        if yes(self.sh_text("[ -f /data/harmony/config/devices.json ] && echo 1 || echo 0")?) {
            if self.request.stock_setup == StockSetup::StartFresh {
                self.notes.push(
                    "this Hub already has a Harmony-NG setup: starting fresh changes nothing \
                     (remove devices and activities in the web UI)"
                        .to_owned(),
                );
            }
            return Ok(StockOutcome::HasSetup);
        }
        if !yes(self.sh_text("[ -f /data/resources/DeviceList.json ] && echo 1 || echo 0")?) {
            return Ok(StockOutcome::None);
        }
        let activity_list = self.sh("cat /data/resources/ActivityList.json 2>/dev/null")?;
        let activities = stock_activity_names(&activity_list.stdout_text());
        match self.request.stock_setup {
            StockSetup::StartFresh => {
                self.sh(&format!(
                    "mkdir -p /data/harmony/config && : > {STOCK_LEFT_OUT_MARK}"
                ))?;
                Ok(StockOutcome::LeftOut { activities })
            }
            choice => {
                let left_out = yes(
                    self.sh_text(&format!("[ -f {STOCK_LEFT_OUT_MARK} ] && echo 1 || echo 0"))?
                );
                if left_out && choice != StockSetup::Import {
                    Ok(StockOutcome::LeftOutBefore)
                } else {
                    let activity_list =
                        activity_list.success().then(|| activity_list.stdout_text());
                    self.bring_in(activities, activity_list)
                }
            }
        }
    }

    /// The Logitech setup into Harmony-NG: the stock files read, converted here, and its files
    /// sent, `devices.json` (the mark of a Harmony-NG setup) last, so a setup cut short is brought
    /// in again by the next deploy.
    fn bring_in(
        &mut self,
        activities: Vec<String>,
        activity_list: Option<String>,
    ) -> Result<StockOutcome, DeployError> {
        let mut read = |name: &str| -> Result<Option<String>, DeployError> {
            let out = self.sh(&format!("cat /data/resources/{name} 2>/dev/null"))?;
            Ok(out.success().then(|| out.stdout_text()))
        };
        let files = stock_setup::StockFiles {
            device_list: read("DeviceList.json")?.unwrap_or_default(),
            activity_list,
            map_list: read("MapList.json")?,
        };
        let converted = match stock_setup::convert(&files) {
            Ok(c) => c,
            Err(e) => {
                return Ok(StockOutcome::NotBroughtIn {
                    activities,
                    reason: e.to_string(),
                })
            }
        };
        let (marker, rest): (Vec<_>, Vec<_>) = converted
            .files
            .iter()
            .partition(|(path, _)| path == "config/devices.json");
        for (path, value) in rest.into_iter().chain(marker) {
            let mut data = serde_json::to_vec_pretty(value).unwrap_or_default();
            data.push(b'\n');
            let name = path.rsplit('/').next().unwrap_or(path).to_owned();
            if !self.send_bytes(&name, &data, &format!("/data/harmony/{path}"), "644", "")? {
                // the rest waits for the next deploy, which brings the setup in again
                return Ok(StockOutcome::NotBroughtIn {
                    activities,
                    reason: format!("{path} could not be sent"),
                });
            }
        }
        self.sh(&format!("rm -f {STOCK_LEFT_OUT_MARK}"))?;
        Ok(StockOutcome::BroughtIn {
            activities,
            devices: converted.devices,
            imported_activities: converted.activities,
            warnings: converted.warnings,
        })
    }

    fn query_hashes(&mut self, pattern: &str) -> Result<(), DeployError> {
        let out = self.sh_text(&format!("md5sum {pattern} 2>/dev/null || true"))?;
        self.hashes = out
            .lines()
            .filter_map(|line| {
                let mut words = line.split_whitespace();
                let md5 = words.next()?;
                let path = words.next()?;
                Some((path.to_owned(), md5.to_lowercase()))
            })
            .collect();
        Ok(())
    }

    /// A dropbearmulti put in the programs folder by hand (the 6.18 root file system has its own).
    fn dropbear(&mut self) -> Result<(), DeployError> {
        let src = self.payload.bin.join("dropbearmulti");
        if !src.is_file() {
            return Ok(());
        }
        let check = self.sh(ED25519_USER_KEY_CHECK)?;
        let answer = check.stdout_text().trim().to_owned();
        let problem = if !check.success() || (answer != "yes" && answer != "no") {
            Some(format!(
                "the Hub's authorized_keys could not be checked ({})",
                if check.stderr_text().is_empty() {
                    "no answer".to_owned()
                } else {
                    check.stderr_text()
                }
            ))
        } else if answer == "no" {
            Some(
                "root's authorized_keys on the Hub has no Ed25519 key line the new SSH server \
                 takes (Ed25519 keys only: the next restart would lock you out)"
                    .to_owned(),
            )
        } else {
            None
        };
        if let Some(problem) = problem {
            self.notes
                .push(format!("dropbearmulti NOT updated: {problem}"));
            self.failures
                .push("/data/harmony/bin/dropbearmulti (no Ed25519 login)".to_owned());
            return Ok(());
        }
        let data = read(&src)?;
        let md5 = md5_hex(&data);
        if self.send_if_changed(
            &src,
            "/data/harmony/bin/dropbearmulti",
            "755",
            DROPBEAR_SELFTEST,
        )? {
            self.sh(&DROPBEAR_LINKS.replace("@dropbear_md5@", &md5))?;
            let line = self.sh_text(ED25519_HOST_KEY)?;
            let line = line.trim().lines().next().unwrap_or("").to_owned();
            match (&self.request.known_hosts, line.is_empty()) {
                (_, true) => self.notes.push(
                    "the Hub's Ed25519 host key could not be read: the server creates it at the \
                     first login"
                        .to_owned(),
                ),
                (Some(path), false) => {
                    let host = self.hub.host().to_owned();
                    if let Err(e) = crate::hub_ssh::record_host_key(&host, &line, path) {
                        self.notes
                            .push(format!("the Hub's Ed25519 host key was not recorded: {e}"));
                    }
                }
                (None, false) => {}
            }
        }
        Ok(())
    }

    /// Copies `src` to `dst` on the Hub when their MD5 differ (the Python tool's
    /// `deploy_file_if_changed`). False when it was not copied (the reason is in the failures).
    fn send_if_changed(
        &mut self,
        src: &Path,
        dst: &str,
        perm: &str,
        selftest: &str,
    ) -> Result<bool, DeployError> {
        if !src.is_file() {
            return Ok(false);
        }
        let data = read(src)?;
        self.send_bytes(&name_of(src), &data, dst, perm, selftest)
    }

    /// [`Self::send_if_changed`] for bytes made here, sent as `name`.
    fn send_bytes(
        &mut self,
        name: &str,
        data: &[u8],
        dst: &str,
        perm: &str,
        selftest: &str,
    ) -> Result<bool, DeployError> {
        let md5 = md5_hex(data);
        if self.hashes.get(dst) == Some(&md5) {
            self.unchanged += 1;
            return Ok(true);
        }
        let ddir = match dst.rfind('/') {
            Some(0) => "/",
            Some(i) => &dst[..i],
            None => ".",
        };
        let size_kb = (data.len() as u64).div_ceil(1024);
        let reply = self.sh_text(&SPACE_CHECK.replace("@ddir@", ddir).replace("@dst@", dst))?;
        let (free_kb, old_kb) = parse_space_reply(&reply);
        let need_kb = size_kb + 32;
        let stage = match free_kb {
            None => format!("{dst}.new"),
            Some(free) if free >= need_kb => format!("{dst}.new"),
            Some(free) if free + old_kb >= need_kb => format!("/tmp/deploy.{name}"),
            Some(free) => {
                self.notes.push(format!(
                    "{name}: {ddir} has {free} KB free and the old copy frees {old_kb} KB, but \
                     {need_kb} KB are needed. Free space on the Hub and deploy again"
                ));
                self.failures.push(format!("{dst} (no space)"));
                return Ok(false);
            }
        };
        let total = data.len() as u64;
        let progress = &mut *self.progress;
        let sent = self
            .hub
            .exec_input(&format!("cat > '{stage}'"), data, COPY, &mut |sent| {
                progress(Stage::Sending {
                    file: name.to_owned(),
                    sent,
                    total,
                })
            })?;
        if !sent.success() {
            self.sh(&format!("rm -f '{stage}' 2>/dev/null"))?;
            self.failures.push(format!("{dst} (upload failed)"));
            return Ok(false);
        }
        let status = self
            .sh_text(
                &INSTALL
                    .replace("@stage@", &stage)
                    .replace("@dst@", dst)
                    .replace("@local_md5@", &md5)
                    .replace("@perm@", perm)
                    .replace("@selftest@", selftest),
            )?
            .trim()
            .to_owned();
        if status == "ok" {
            self.sent += 1;
            return Ok(true);
        }
        let status = if status.is_empty() {
            "no reply".to_owned()
        } else {
            status
        };
        self.failures.push(format!("{dst} ({status})"));
        Ok(false)
    }

    /// The web UI: the assets, then the page, then the old assets removed. An asset refused for
    /// room purges the old assets first and is tried once more.
    fn web_ui(&mut self) -> Result<(), DeployError> {
        let www = self.payload.www.clone();
        let files = web_files(&www);
        let is_page = |rel: &str| !rel.contains('/') && rel.starts_with("index.html");
        let mut purged = false;
        for (rel, path) in files.iter().filter(|(rel, _)| !is_page(rel)) {
            let dst = format!("/cache/www/{rel}");
            let before = self.failures.len();
            if self.send_if_changed(path, &dst, "644", "")? {
                continue;
            }
            if purged || self.failures[before..] != [format!("{dst} (no space)")] {
                continue;
            }
            self.purge_old_assets()?;
            purged = true;
            self.failures.truncate(before);
            self.send_if_changed(path, &dst, "644", "")?;
        }
        let www_failed = |f: &[String]| f.iter().any(|f| f.starts_with("/cache/www/"));
        if www_failed(&self.failures) {
            self.notes.push(if purged {
                "web UI: the old assets were removed for room and the new ones are not all there: \
                 the web UI does not load until a deploy gets through. Free space on /cache and \
                 deploy again"
                    .to_owned()
            } else {
                "web UI: an asset was not deployed, so the page and the old assets were left \
                 alone: the Hub keeps its whole old web UI"
                    .to_owned()
            });
            return Ok(());
        }
        for (rel, path) in files.iter().filter(|(rel, _)| is_page(rel)) {
            self.send_if_changed(path, &format!("/cache/www/{rel}"), "644", "")?;
        }
        if www_failed(&self.failures) {
            self.notes.push(if purged {
                "web UI: the page was not deployed after the old assets were removed for room: \
                 the web UI does not load until a deploy gets through"
                    .to_owned()
            } else {
                "web UI: the page was not deployed, so the old assets were left alone: the Hub \
                 keeps its old web UI"
                    .to_owned()
            });
            return Ok(());
        }
        if !purged {
            self.purge_old_assets()?;
        }
        Ok(())
    }

    /// Removes the Hub's web UI assets the web UI here no longer has.
    fn purge_old_assets(&mut self) -> Result<(), DeployError> {
        let assets = self.payload.www.join("assets");
        for name in self.sh_text(LIST_ASSETS)?.lines().map(str::trim) {
            if !name.is_empty() && !assets.join(name).is_file() {
                self.sh(&format!(
                    "rm -f '/cache/www/assets/{name}' 2>/dev/null || true"
                ))?;
            }
        }
        Ok(())
    }

    fn service_pids(&mut self) -> Result<Vec<String>, DeployError> {
        Ok(self
            .sh_text(&format!("pidof {SERVICES} 2>/dev/null || true"))?
            .split_whitespace()
            .map(str::to_owned)
            .collect())
    }

    /// The daemons' PIDs once hub_daemon runs as a new process (not one of `old`), or `None` after
    /// a minute, with whether the last checks found no SSH connection. `init.sh restart` stops
    /// the old ones first (up to about 10 s) and the start takes a few more.
    fn wait_for_services(&mut self, old: &[String]) -> (Option<String>, bool) {
        let mut elapsed = Duration::ZERO;
        let wait = |d: Duration, elapsed: &mut Duration, sleep: &mut dyn FnMut(Duration)| {
            sleep(d);
            *elapsed += d;
        };
        wait(Duration::from_secs(3), &mut elapsed, self.sleep);
        let mut failed = 0;
        loop {
            let started = Instant::now();
            let answer = self
                .hub
                .exec("pidof hub_daemon 2>/dev/null || true", b"", RUN);
            elapsed += started.elapsed();
            match answer {
                Ok(out) if out.success() => {
                    failed = 0;
                    if out
                        .stdout_text()
                        .split_whitespace()
                        .any(|p| !old.iter().any(|o| o == p))
                    {
                        let mut pids = self.service_pids().unwrap_or_default();
                        pids.sort_by_key(|p| p.parse::<u64>().unwrap_or(u64::MAX));
                        return (Some(pids.join(" ")), false);
                    }
                }
                Ok(_) => failed = 0,
                Err(_) => failed += 1,
            }
            if elapsed + Duration::from_secs(2) >= SERVICES_WAIT {
                break;
            }
            wait(Duration::from_secs(2), &mut elapsed, self.sleep);
        }
        (None, failed >= 2)
    }
}

/// The free-room answer `<free> <total> <old>` in KB: (free, or `None` when unknown, and what
/// the old copy frees). A file system of 0 KB in all (a tmpfs without size= on the old kernel)
/// has no usable figure.
pub fn parse_space_reply(reply: &str) -> (Option<u64>, u64) {
    let words: Vec<&str> = reply.split_whitespace().collect();
    let number = |w: &str| {
        if !w.is_empty() && w.bytes().all(|b| b.is_ascii_digit()) {
            w.parse::<u64>().ok()
        } else {
            None
        }
    };
    if words.len() < 3 || words[0] == "unknown" || number(words[0]).is_none() {
        let old = words.last().and_then(|w| number(w)).unwrap_or(0);
        return (None, old);
    }
    let free = number(words[0]);
    let total = number(words[1]);
    let old = number(words[2]).unwrap_or(0);
    (if total == Some(0) { None } else { free }, old)
}

/// The names of the Logitech setup's activities (not PowerOff), in the stock order.
pub fn stock_activity_names(json: &str) -> Vec<String> {
    use serde_json::Value;
    let Ok(stock) = serde_json::from_str::<Value>(json) else {
        return Vec::new();
    };
    let truthy = |v: Option<&Value>| -> Option<Value> {
        match v {
            None | Some(Value::Null) | Some(Value::Bool(false)) => None,
            Some(Value::String(s)) if s.is_empty() => None,
            Some(Value::Number(n)) if n.as_f64() == Some(0.0) => None,
            Some(Value::Array(a)) if a.is_empty() => None,
            Some(Value::Object(o)) if o.is_empty() => None,
            Some(v) => Some(v.clone()),
        }
    };
    let text = |v: &Value| match v {
        Value::String(s) => s.clone(),
        other => other.to_string(),
    };
    let list = match &stock {
        Value::Object(o) => o.get("Activities").cloned().unwrap_or(Value::Null),
        other => other.clone(),
    };
    let Value::Array(entries) = list else {
        return Vec::new();
    };
    let mut found: Vec<(i64, usize, String)> = Vec::new();
    for entry in &entries {
        let activity = match entry {
            Value::Object(o) if o.contains_key("Activity") => &o["Activity"],
            other => other,
        };
        let Value::Object(a) = activity else {
            continue;
        };
        let id = truthy(a.get("Id-"))
            .or_else(|| truthy(a.get("Id")))
            .map(|v| text(&v))
            .unwrap_or_default();
        if matches!(id.trim(), "" | "0" | "-1") {
            continue;
        }
        let order = truthy(a.get("ActivityOrder"))
            .or_else(|| truthy(a.get("Order")))
            .and_then(|v| match v {
                Value::Number(n) => n.as_i64().or_else(|| n.as_f64().map(|f| f as i64)),
                Value::String(s) => s.trim().parse().ok(),
                _ => None,
            })
            .unwrap_or(0);
        let name = truthy(a.get("Name"))
            .map(|v| text(&v))
            .unwrap_or_else(|| "Activity".to_owned());
        found.push((order, found.len(), name));
    }
    found.sort();
    found.into_iter().map(|(_, _, name)| name).collect()
}

/// One command for a Hub on the 6.18 system: a `mark` line per mark of a failed kernel write,
/// then the SHA-256 of the first `kernel_len` bytes of the kernel partitions and of the first
/// `root_len` bytes of root (`install_kernel6.hub_images_cmd`).
pub fn hub_images_cmd(kernel_len: usize, root_len: usize) -> String {
    format!(
        "for f in {KERNEL_MARKS}; do [ -e \"$f\" ] && echo mark; done; p() {{ n=$(grep \
         \"\\\"$1\\\"\" /proc/mtd | cut -d: -f1); [ -n \"$n\" ] && echo /dev/$n; }}; cat $(p \
         kernel) $(p kernel2) </dev/null 2>/dev/null | head -c {kernel_len} | sha256sum; k=$(p \
         root); [ -n \"$k\" ] && head -c {root_len} $k 2>/dev/null | sha256sum; true"
    )
}

/// [`hub_images_cmd`]'s answer: a mark set, the kernel's SHA-256, the root's (`""` unread).
pub fn parse_hub_images(out: &str) -> (bool, String, String) {
    let mut marked = false;
    let mut hashes = Vec::new();
    for line in out.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        if words == ["mark"] {
            marked = true;
        } else if let Some(w) = words.first() {
            if w.len() == 64 && w.chars().all(|c| c.is_ascii_hexdigit()) {
                let w = w.to_lowercase();
                hashes.push(if w == EMPTY_SHA256 { String::new() } else { w });
            }
        }
    }
    hashes.extend([String::new(), String::new()]);
    (marked, hashes[0].clone(), hashes[1].clone())
}

/// Whether the icon archive has the pack index the Hub reads single icons with
/// (`tools/icon_pack.py` `is_packed`).
pub fn icons_packed(path: &Path) -> bool {
    let mut head = [0u8; 36];
    let read = fs::File::open(path).and_then(|mut f| {
        use std::io::Read;
        f.read_exact(&mut head)
    });
    read.is_ok() && head[..4] == *b"\x1f\x8b\x08\x04" && &head[12..14] == b"HI" && head[16] == 1
}

/// The ELF machine of a file; `None` when it is not an ELF file.
fn elf_machine(path: &Path) -> Option<u16> {
    let mut head = [0u8; 20];
    use std::io::Read;
    fs::File::open(path).ok()?.read_exact(&mut head).ok()?;
    if &head[..4] != b"\x7fELF" {
        return None;
    }
    Some(if head[5] == 1 {
        u16::from_le_bytes([head[18], head[19]])
    } else {
        u16::from_be_bytes([head[18], head[19]])
    })
}

/// The files of `dir` (not folders), by name.
fn sorted_files(dir: &Path) -> Vec<PathBuf> {
    let mut files: Vec<PathBuf> = fs::read_dir(dir)
        .map(|entries| {
            entries
                .filter_map(Result::ok)
                .map(|e| e.path())
                .filter(|p| p.is_file())
                .collect()
        })
        .unwrap_or_default();
    files.sort();
    files
}

/// Every file under `www`, as (path below it with `/`, path here), by that relative path.
fn web_files(www: &Path) -> Vec<(String, PathBuf)> {
    fn walk(dir: &Path, base: &Path, out: &mut Vec<(String, PathBuf)>) {
        let Ok(entries) = fs::read_dir(dir) else {
            return;
        };
        for entry in entries.filter_map(Result::ok) {
            let path = entry.path();
            if path.is_dir() {
                walk(&path, base, out);
            } else if path.is_file() {
                let rel = path
                    .strip_prefix(base)
                    .map(|r| {
                        r.components()
                            .map(|c| c.as_os_str().to_string_lossy().into_owned())
                            .collect::<Vec<_>>()
                            .join("/")
                    })
                    .unwrap_or_default();
                out.push((rel, path));
            }
        }
    }
    let mut files = Vec::new();
    walk(www, www, &mut files);
    files.sort();
    files
}

fn read(path: &Path) -> Result<Vec<u8>, DeployError> {
    fs::read(path).map_err(|error| DeployError::Local {
        path: path.to_owned(),
        error,
    })
}

fn name_of(path: &Path) -> String {
    path.file_name()
        .map(|n| n.to_string_lossy().into_owned())
        .unwrap_or_default()
}

fn md5_hex(data: &[u8]) -> String {
    hex(&Md5::digest(data))
}

fn sha256_hex(data: &[u8]) -> String {
    hex(&Sha256::digest(data))
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::hub_ssh::Output as Answer;
    use std::io::Write;

    const ELF: [u8; 64] = {
        let mut h = [0u8; 64];
        h[0] = 0x7f;
        h[1] = b'E';
        h[2] = b'L';
        h[3] = b'F';
        h[4] = 1;
        h[5] = 2;
        h[6] = 1;
        h[19] = 8;
        h
    };

    fn elf(name: &str) -> Vec<u8> {
        [&ELF[..], name.as_bytes()].concat()
    }

    /// The release of `tests/fixtures/deploy_hub_transcript.py` (FILES), the same bytes.
    fn release_files() -> Vec<(&'static str, Vec<u8>)> {
        let mut icons = b"\x1f\x8b\x08\x04".to_vec();
        icons.extend([0u8; 8]);
        icons.extend(b"HI");
        icons.extend([0u8; 2]);
        icons.push(1);
        icons.extend([0u8; 100]);
        let image = |magic: &[u8]| [magic, &[0u8; 60][..]].concat();
        vec![
            ("bin/hub_daemon", elf("daemon")),
            ("bin/hub_rf", elf("rf")),
            ("bin/hub_btstack", elf("btstack")),
            ("bin/hub_util", elf("util")),
            ("bin/hub_fetch", elf("fetch")),
            ("bin/libbearssl.so.0", elf("bearssl")),
            ("bin/platform", b"v4\n".to_vec()),
            ("tools/bin/busybox", elf("busybox")),
            ("scripts/init.sh", b"#!/bin/sh\n# init\n".to_vec()),
            ("scripts/rcS.local", b"#!/bin/sh\n# rcS\n".to_vec()),
            ("scripts/update.sh", b"#!/bin/sh\n# update\n".to_vec()),
            (
                "config/cacert.pem",
                b"-----BEGIN CERTIFICATE-----\n".to_vec(),
            ),
            ("VERSION", b"4.1.0\n".to_vec()),
            ("www/index.html.gz", b"\x1f\x8b page".to_vec()),
            ("www/favicon.png", b"\x89PNG".to_vec()),
            ("www/assets/app.js", b"console.log(1)\n".to_vec()),
            ("www/assets/themes/dark.css", b"body{}\n".to_vec()),
            ("icons.tar.gz", icons),
            (
                "kernel6/harmony-hub-flash.uImage",
                image(b"\x27\x05\x19\x56"),
            ),
            ("kernel6/harmony-hub-rootfs.sqfs", image(b"hsqs")),
        ]
    }

    const ACTIVITIES: &str = r#"{"Activities": [{"Activity": {"Id": "123", "Name": "Watch TV", "ActivityOrder": 2}}, {"Activity": {"Id": "-1", "Name": "PowerOff"}}, {"Activity": {"Id": "456", "Name": "Listen to Music", "ActivityOrder": 1}}]}"#;
    const DEVICES: &str = r#"{"DevicesWithFeatures": [{"Device": {"Id-": 75563901, "Name": "TV", "Transport": 1}, "Commands": [{"Name": "PowerOn"}, {"Name": "VolumeUp"}]}]}"#;
    const ON_HUB: [(&str, &str); 5] = [
        ("/data/harmony/VERSION", "VERSION"),
        ("/data/harmony/bin/hub_daemon", "bin/hub_daemon"),
        ("/cache/www/favicon.png", "www/favicon.png"),
        (
            "/cache/www/assets/themes/dark.css",
            "www/assets/themes/dark.css",
        ),
        ("/cache/www/index.html.gz", "www/index.html.gz"),
    ];

    /// A release folder with the fixture's files; removed when dropped.
    struct Release(PathBuf);

    impl Release {
        fn new(name: &str) -> Self {
            let dir =
                std::env::temp_dir().join(format!("hng-deploy-{name}-{}", std::process::id()));
            let _ = fs::remove_dir_all(&dir);
            for (rel, data) in release_files() {
                let path = dir.join(rel);
                fs::create_dir_all(path.parent().unwrap()).unwrap();
                fs::write(path, data).unwrap();
            }
            Self(dir)
        }

        fn payload(&self) -> Payload {
            Payload::in_folder(&self.0)
        }
    }

    impl Drop for Release {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    /// The fake Hub of `tests/fixtures/deploy_hub_transcript.py`: the same answers.
    struct FakeHub {
        again: bool,
        restarted: bool,
        purged: bool,
        files: HashMap<&'static str, Vec<u8>>,
        log: Vec<serde_json::Value>,
        /// Commands that fail as a dropped connection would.
        drop_on: Option<&'static str>,
        uname_r: &'static str,
        platform: &'static str,
        daemon_comes_back: bool,
        /// An install the Hub refuses: the first whose command names this.
        refuse_install: Option<&'static str>,
    }

    impl FakeHub {
        fn new(again: bool) -> Self {
            Self {
                again,
                restarted: false,
                purged: false,
                files: release_files().into_iter().collect(),
                log: Vec::new(),
                drop_on: None,
                uname_r: "6.18.65-harmony\n",
                platform: "v4\n",
                daemon_comes_back: true,
                refuse_install: None,
            }
        }

        fn answer(&mut self, cmd: &str) -> (u32, String) {
            let f = &self.files;
            let a = |s: &str| (0, s.to_owned());
            match cmd {
                "uname -m" => a("mips\n"),
                "uname -r" => a(self.uname_r),
                c if c.starts_with("for f in /tmp/harmony_kernel_incomplete") => a(&format!(
                    "{}  -\n{}  -\n",
                    sha256_hex(&f["kernel6/harmony-hub-flash.uImage"]),
                    sha256_hex(&f["kernel6/harmony-hub-rootfs.sqfs"])
                )),
                "cat /rom/etc/harmony/platform 2>/dev/null || echo v4" => a(self.platform),
                c if c.starts_with("cat /sys/class/net/ath0/address") => a("00:11:22:aa:bb:cc\n"),
                c if c.starts_with("walk() {") => a(if self.again {
                    ""
                } else {
                    "120 0123 /data/resources/DeviceList.json\n"
                }),
                "[ -f /data/harmony/config/devices.json ] && echo 1 || echo 0" => {
                    a(if self.again { "1\n" } else { "0\n" })
                }
                "[ -f /data/resources/DeviceList.json ] && echo 1 || echo 0" => a("1\n"),
                "cat /data/resources/ActivityList.json 2>/dev/null" => a(ACTIVITIES),
                "cat /data/resources/DeviceList.json 2>/dev/null" => a(DEVICES),
                "cat /data/resources/MapList.json 2>/dev/null" => (1, String::new()),
                c if c.starts_with("md5sum /data/harmony/bin/*") => {
                    if !self.again {
                        return a("");
                    }
                    a(&ON_HUB
                        .iter()
                        .map(|(dst, src)| format!("{}  {dst}\n", md5_hex(&f[src])))
                        .collect::<String>())
                }
                c if c.starts_with("mkdir -p '") => {
                    if self.again && c.contains("/cache/www/assets/app.js") && !self.purged {
                        a("10 30000 0\n")
                    } else {
                        a("20000 30000 0\n")
                    }
                }
                c if c.starts_with("s='") => {
                    if self.refuse_install.is_some_and(|r| c.contains(r)) {
                        a("staged-mismatch\n")
                    } else {
                        a("ok\n")
                    }
                }
                c if c.starts_with("for f in /cache/www/assets/*") => {
                    a(if self.again { "app.js\nold.js\n" } else { "" })
                }
                c if c.starts_with("rm -f '/cache/www/assets/") => {
                    self.purged = true;
                    a("")
                }
                c if c.starts_with("cur=$(cat /data/harmony/skin") => a("15\n"),
                "pidof hub_daemon hub_rf hub_btstack 2>/dev/null || true" => a(if self.restarted {
                    "201 202 203\n"
                } else {
                    "101 102 103\n"
                }),
                c if c.starts_with("for f in /data/harmony/bin/* /data/harmony/*.sh") => {
                    self.restarted = self.daemon_comes_back;
                    a("")
                }
                "pidof hub_daemon 2>/dev/null || true" => {
                    a(if self.restarted { "201\n" } else { "101\n" })
                }
                _ => a(""),
            }
        }
    }

    impl Remote for FakeHub {
        fn exec(&mut self, command: &str, input: &[u8], _: Duration) -> Result<Answer, SshError> {
            if input.is_empty() {
                self.log.push(serde_json::json!(["run", command]));
            } else {
                self.log
                    .push(serde_json::json!(["send", command, input.len()]));
            }
            if self.drop_on.is_some_and(|d| command.starts_with(d)) {
                return Err(SshError::Broken {
                    host: "10.0.0.9".to_owned(),
                    reason: "connection reset".to_owned(),
                });
            }
            let (status, out) = self.answer(command);
            Ok(Answer {
                status: Some(status),
                stdout: out.into_bytes(),
                stderr: Vec::new(),
            })
        }

        fn exec_to(
            &mut self,
            command: &str,
            out: &mut dyn Write,
            _: Duration,
            _: &mut dyn FnMut(u64),
        ) -> Result<(Option<u32>, Vec<u8>), SshError> {
            self.log.push(serde_json::json!(["read", command]));
            out.write_all(&crate::hub::config_backup::tests::archive(&[(
                "data/harmony/VERSION",
                b"4.0.0\n",
            )]))
            .unwrap();
            Ok((Some(0), Vec::new()))
        }

        fn host(&self) -> &str {
            "10.0.0.9"
        }
    }

    fn request(again: bool, backups: Option<PathBuf>) -> Request {
        Request {
            backups,
            stock_setup: if again {
                StockSetup::Keep
            } else {
                StockSetup::StartFresh
            },
            kernel_check: again,
            known_hosts: None,
        }
    }

    fn run(
        hub: &mut FakeHub,
        release: &Release,
        request: &Request,
    ) -> Result<Deployed, DeployError> {
        deploy(hub, &release.payload(), request, &mut |_| {}, &mut |_| {})
    }

    #[test]
    fn the_python_tools_transcript() {
        let recorded: serde_json::Value = serde_json::from_str(include_str!(
            "../../tests/fixtures/deploy_hub_transcript.json"
        ))
        .unwrap();
        for (scenario, again) in [("fresh", false), ("again", true)] {
            let release = Release::new(scenario);
            let backups = release.0.join("backups");
            let mut hub = FakeHub::new(again);
            let done = run(
                &mut hub,
                &release,
                &request(again, (!again).then_some(backups)),
            )
            .unwrap_or_else(|e| panic!("{scenario}: {e}"));
            let expected = recorded[scenario].as_array().unwrap();
            for (i, (got, want)) in hub.log.iter().zip(expected).enumerate() {
                assert_eq!(got, want, "{scenario}: command {i} differs");
            }
            assert_eq!(
                hub.log.len(),
                expected.len(),
                "{scenario}: number of commands"
            );
            assert_eq!(done.pids, "201 202 203");
            if again {
                assert_eq!(done.stock_setup, StockOutcome::HasSetup);
                assert_eq!((done.sent, done.unchanged), (13, 5));
                assert!(done.backup.is_none());
            } else {
                assert_eq!(
                    done.stock_setup,
                    StockOutcome::LeftOut {
                        activities: vec!["Listen to Music".to_owned(), "Watch TV".to_owned()]
                    }
                );
                let backup = done.backup.expect("a backup");
                assert!(matches!(backup.golden, config_backup::Golden::Made { .. }));
                assert!(backup.rolling.is_file());
            }
        }
    }

    /// The files the deploy sent, in order.
    fn sent(hub: &FakeHub) -> Vec<String> {
        hub.log
            .iter()
            .filter(|e| e[0] == "send")
            .map(|e| e[1].as_str().unwrap().to_owned())
            .collect()
    }

    #[test]
    fn keeping_a_stock_setup_brings_it_in() {
        let release = Release::new("keep");
        let mut hub = FakeHub::new(false);
        let mut asked = request(false, None);
        asked.stock_setup = StockSetup::Keep;
        let done = run(&mut hub, &release, &asked).unwrap();
        let StockOutcome::BroughtIn {
            activities,
            devices,
            imported_activities,
            warnings,
        } = &done.stock_setup
        else {
            panic!("{:?}", done.stock_setup);
        };
        assert_eq!(activities, &["Listen to Music", "Watch TV"]);
        assert_eq!((*devices, *imported_activities), (1, 3));
        assert!(warnings.is_empty(), "{warnings:?}");
        // the setup's files, the same as the conversion here, devices.json the last of them
        let expected = stock_setup::convert(&stock_setup::StockFiles {
            device_list: DEVICES.to_owned(),
            activity_list: Some(ACTIVITIES.to_owned()),
            map_list: None,
        })
        .unwrap();
        let setup: Vec<String> = sent(&hub)
            .into_iter()
            .filter(|c| c.contains("/config/") && c.contains(".json") || c.contains("remote_slot"))
            .collect();
        assert_eq!(setup.len(), expected.files.len(), "{setup:?}");
        assert_eq!(
            setup.last().unwrap(),
            "cat > '/data/harmony/config/devices.json.new'"
        );
        let marked_off = hub
            .log
            .iter()
            .position(|e| e[1] == "rm -f /data/harmony/config/.stock_setup_left_out");
        let last_sent = hub
            .log
            .iter()
            .position(|e| e[1] == "cat > '/data/harmony/config/devices.json.new'");
        assert!(marked_off > last_sent, "the mark goes once the setup is in");
        // nothing marked as left out
        assert!(!hub.log.iter().any(|e| e[1]
            .as_str()
            .unwrap()
            .contains(": > /data/harmony/config/.stock")));
        assert!(done.render_text().contains("brought in: 1 devices"));
    }

    #[test]
    fn a_setup_cut_short_leaves_devices_json_for_the_next_deploy() {
        let release = Release::new("keep-refused");
        let mut hub = FakeHub::new(false);
        hub.refuse_install = Some("/data/harmony/config/activities.json");
        let mut asked = request(false, None);
        asked.stock_setup = StockSetup::Keep;
        let err = run(&mut hub, &release, &asked).unwrap_err();
        assert!(
            matches!(&err, DeployError::NotAllDeployed { files } if files.iter().any(|f| f.contains("activities.json"))),
            "{err:?}"
        );
        assert!(!sent(&hub).iter().any(|c| c.contains("devices.json")));
        assert!(!hub
            .log
            .iter()
            .any(|e| e[1] == "rm -f /data/harmony/config/.stock_setup_left_out"));
    }

    #[test]
    fn a_hub_on_the_stock_kernel_is_refused_before_anything() {
        let release = Release::new("stock");
        let mut hub = FakeHub::new(false);
        hub.uname_r = "2.6.31\n";
        let error = run(&mut hub, &release, &request(false, None)).unwrap_err();
        assert!(matches!(error, DeployError::NotSwitched { .. }), "{error}");
        assert!(!error.hub_changed());
        assert_eq!(hub.log.len(), 2);
    }

    #[test]
    fn another_platform_is_refused_before_anything() {
        let release = Release::new("platform");
        let mut hub = FakeHub::new(false);
        hub.platform = "v4-time64\n";
        let error = run(&mut hub, &release, &request(false, None)).unwrap_err();
        assert!(
            matches!(error, DeployError::PlatformDiffers { .. }),
            "{error}"
        );
        fs::remove_file(release.0.join("bin/platform")).unwrap();
        let mut hub = FakeHub::new(false);
        let error = run(&mut hub, &release, &request(false, None)).unwrap_err();
        assert!(matches!(error, DeployError::NoPlatform { .. }), "{error}");
    }

    #[test]
    fn other_images_on_the_hub_are_refused() {
        let release = Release::new("images");
        fs::write(release.0.join("kernel6/harmony-hub-flash.uImage"), b"other").unwrap();
        let mut hub = FakeHub::new(true);
        hub.files.insert(
            "kernel6/harmony-hub-flash.uImage",
            release_files()[18].1.clone(),
        );
        let error = run(&mut hub, &release, &request(true, None)).unwrap_err();
        assert!(
            matches!(error, DeployError::SystemDiffers { .. }),
            "{error}"
        );
        assert!(!error.hub_changed());
    }

    #[test]
    fn missing_programs_are_named() {
        let release = Release::new("missing");
        fs::remove_file(release.0.join("bin/hub_rf")).unwrap();
        let error = run(&mut FakeHub::new(false), &release, &request(false, None)).unwrap_err();
        assert!(error.to_string().contains("hub_rf"), "{error}");
    }

    #[test]
    fn a_deploy_cut_short_starts_the_services_again() {
        let release = Release::new("cut");
        let mut hub = FakeHub::new(false);
        hub.drop_on = Some("sh /data/harmony/update.sh cleanup");
        let error = run(&mut hub, &release, &request(false, None)).unwrap_err();
        match &error {
            DeployError::EndedEarly { services, .. } => {
                assert_eq!(*services, Restarted::Running("201 202 203".to_owned()))
            }
            other => panic!("{other}"),
        }
        assert!(error.hub_changed());
        assert!(error.to_string().contains("running again"), "{error}");
    }

    #[test]
    fn services_that_do_not_come_back_are_said() {
        let release = Release::new("noback");
        let mut hub = FakeHub::new(false);
        hub.daemon_comes_back = false;
        let error = run(&mut hub, &release, &request(false, None)).unwrap_err();
        assert!(
            matches!(
                error,
                DeployError::ServicesNotBack {
                    unreachable: false,
                    ..
                }
            ),
            "{error}"
        );
    }

    #[test]
    fn room_answers() {
        assert_eq!(parse_space_reply("20000 30000 12\n"), (Some(20000), 12));
        assert_eq!(parse_space_reply("0 0 5"), (None, 5));
        assert_eq!(parse_space_reply("unknown unknown 7"), (None, 7));
        assert_eq!(parse_space_reply(""), (None, 0));
    }

    #[test]
    fn activity_names_in_the_stock_order() {
        assert_eq!(
            stock_activity_names(ACTIVITIES),
            ["Listen to Music", "Watch TV"]
        );
        assert_eq!(
            stock_activity_names(r#"[{"Id": 7, "Name": "Games"}, {"Id": 0}]"#),
            ["Games"]
        );
        assert!(stock_activity_names("not json").is_empty());
    }

    #[test]
    fn hub_image_answers() {
        let k = "a".repeat(64);
        let (marked, hub_k, hub_r) =
            parse_hub_images(&format!("mark\n{k}  -\n{EMPTY_SHA256}  -\n"));
        assert!(marked);
        assert_eq!(hub_k, k);
        assert_eq!(hub_r, "");
        assert_eq!(
            hub_images_cmd(111, 222),
            r#"for f in /tmp/harmony_kernel_incomplete /data/harmony/kernel_retry; do [ -e "$f" ] && echo mark; done; p() { n=$(grep "\"$1\"" /proc/mtd | cut -d: -f1); [ -n "$n" ] && echo /dev/$n; }; cat $(p kernel) $(p kernel2) </dev/null 2>/dev/null | head -c 111 | sha256sum; k=$(p root); [ -n "$k" ] && head -c 222 $k 2>/dev/null | sha256sum; true"#
        );
    }

    #[test]
    fn a_release_and_a_checkout() {
        let release = Release::new("layout");
        let p = release.payload();
        assert_eq!(p.layout, Layout::Release);
        assert_eq!(p.version().as_deref(), Some("4.1.0"));
        assert_eq!(p.libs(), [release.0.join("bin").join("libbearssl.so.0")]);
        assert!(p.missing().is_empty());
        assert!(p.not_for_the_hub().is_empty());
        let checkout = std::env::temp_dir().join(format!("hng-checkout-{}", std::process::id()));
        fs::create_dir_all(checkout.join("payload").join("bin")).unwrap();
        let c = Payload::in_folder(&checkout);
        let _ = fs::remove_dir_all(&checkout);
        assert_eq!(c.layout, Layout::Checkout);
        assert_eq!(c.missing().len(), 4);
    }
}
