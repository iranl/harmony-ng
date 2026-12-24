//! Opening a Harmony device over USB, per operating system.
//!
//! - **Windows and macOS:** the system's HID API (crate `hidapi`), no driver.
//! - **Linux:** the kernel ignores the Harmony HID range (`hid_ignore()`), so
//!   there is no hidraw node: the device is opened through usbfs (crate
//!   `nusb`), as `tools/harmony_hid.py` does since #242. That needs read and
//!   write access to the node, given by the udev rule of
//!   `docs/FIRST_INSTALL_HUB.md`.

use super::client::Transport;
use super::UsbError;

/// Logitech's USB vendor id.
pub const VENDOR_ID: u16 = 0x046D;

/// A Harmony device model, by its USB product id.
#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Model {
    /// Harmony Hub (`046D:C129`).
    Hub,
    /// Harmony Pro Hub (`046D:C132`).
    HubPro,
}

impl Model {
    /// The Hub models, in the order they are looked for.
    pub const HUBS: [Model; 2] = [Model::Hub, Model::HubPro];

    /// The USB product id.
    pub fn product_id(self) -> u16 {
        match self {
            Self::Hub => 0xC129,
            Self::HubPro => 0xC132,
        }
    }

    /// The model for a product id, among the Hubs.
    pub fn from_product_id(product_id: u16) -> Option<Self> {
        Self::HUBS
            .into_iter()
            .find(|m| m.product_id() == product_id)
    }

    /// The name shown to people.
    pub fn name(self) -> &'static str {
        match self {
            Self::Hub => "Harmony Hub",
            Self::HubPro => "Harmony Pro Hub",
        }
    }
}

/// A Hub opened over USB.
pub struct Opened {
    /// Which model answered.
    pub model: Model,
    /// The reports of the device.
    pub transport: Box<dyn Transport>,
}

/// Opens one Hub. Refuses to guess when multiple Hubs are connected.
pub fn open_hub() -> Result<Opened, UsbError> {
    platform::open_hub()
}

/// Initialize HIDAPI's macOS run loop on the UI thread before starting USB polling.
#[cfg(target_os = "macos")]
pub fn initialize_on_main_thread() {
    let _ = hidapi::HidApi::new();
}

/// Count matching interfaces without opening a Hub or collecting serial numbers.
#[cfg(target_os = "macos")]
pub fn matching_interfaces() -> Result<usize, hidapi::HidError> {
    let api = hidapi::HidApi::new()?;
    Ok(api
        .device_list()
        .filter(|d| d.vendor_id() == VENDOR_ID && Model::from_product_id(d.product_id()).is_some())
        .count())
}

#[cfg(any(windows, target_os = "macos"))]
mod platform {
    use std::time::Duration;

    use hidapi::{HidApi, HidDevice, HidError};

    use super::super::frame::{Report, REPORT_LEN};
    use super::super::UsbError;
    use super::{Model, Opened, Transport, VENDOR_ID};

    pub fn open_hub() -> Result<Opened, UsbError> {
        let api = HidApi::new().map_err(os_error)?;
        let found: Vec<_> = api
            .device_list()
            .filter(|info| info.vendor_id() == VENDOR_ID)
            .filter_map(|info| Model::from_product_id(info.product_id()).map(|m| (m, info)))
            .collect();
        let Some(&(model, info)) = found.first() else {
            return Err(UsbError::NotFound);
        };
        if found.len() != 1 {
            return Err(UsbError::Os {
                detail: "Multiple Harmony Hubs detected. Connect only the Hub you want to use."
                    .to_owned(),
            });
        }
        let device = info
            .open_device(&api)
            .map_err(|error| open_error(model, error))?;
        Ok(Opened {
            model,
            transport: Box::new(Hid(device)),
        })
    }

    /// Maps a `hidapi` open failure to [`UsbError`].
    ///
    /// What `hidapi` 2.6 exposes per platform:
    /// - **macOS (`etc/hidapi/mac/hid.c`):** `IOHIDDeviceOpen` (with
    ///   `kIOHIDOptionsTypeSeizeDevice`) formats
    ///   `"(0x%08X) <mach_error_string>"` into [`HidError::HidApiError`],
    ///   distinguishing permission denials (`kIOReturnNotPermitted`
    ///   `0xE00002E2`, `kIOReturnNotPrivileged` `0xE00002C1`), exclusive-open
    ///   conflicts (`kIOReturnExclusiveAccess` `0xE00002C5`, `kIOReturnBusy`
    ///   `0xE00002D5`), and removal races (`kIOReturnNoDevice` `0xE00002C0`,
    ///   `kIOReturnNotAttached` `0xE00002D9`, missing Mach registry entry).
    /// - **Windows (`windows-native` backend):** `CreateFileW` wraps
    ///   `GetLastError()` in [`HidError::IoError`], distinguishing
    ///   `ERROR_ACCESS_DENIED` (`5`) from `ERROR_SHARING_VIOLATION` (`32`) /
    ///   `ERROR_LOCK_VIOLATION` (`33`) and disconnect errors (`2`, `3`, `433`,
    ///   `1167`) when both open attempts fail. Note that when
    ///   `CreateFileW(GENERIC_READ | GENERIC_WRITE)` fails, `hidapi`'s
    ///   `windows-native` backend retries `CreateFileW` with
    ///   `dwDesiredAccess = 0` (for keyboard/mouse feature reports); if that
    ///   metadata-only handle succeeds, `open_device` returns `Ok` and the
    ///   failure only surfaces on the first `write` (`ERROR_ACCESS_DENIED`),
    ///   which `hidapi` cannot tell apart from an ACL denial without calling
    ///   `CreateFileW` directly (`docs/APP_TOOLS_CONTRACTS.md` §7.5.2).
    pub(super) fn open_error(model: Model, error: HidError) -> UsbError {
        match error {
            HidError::IoError { error } => super::classify_io_open_error(model, &error),
            HidError::HidApiError { message } => super::classify_hid_open_message(model, &message),
            other => os_error(other),
        }
    }

    struct Hid(HidDevice);

    impl Transport for Hid {
        fn write_report(&mut self, report: &Report) -> Result<(), UsbError> {
            // report ID 0 first: the device has no numbered reports
            let mut buf = [0u8; REPORT_LEN + 1];
            buf[1..].copy_from_slice(report);
            match self.0.write(&buf) {
                Ok(n) if n >= REPORT_LEN => Ok(()),
                Ok(n) => Err(UsbError::Os {
                    detail: format!("wrote {n} of {} bytes of a report", buf.len()),
                }),
                Err(error) => Err(os_error(error)),
            }
        }

        fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError> {
            let mut buf = [0u8; REPORT_LEN + 1];
            let millis = i32::try_from(timeout.as_millis()).unwrap_or(i32::MAX);
            let n = self.0.read_timeout(&mut buf, millis).map_err(os_error)?;
            // a leading report ID 0 when the backend keeps it
            let data = match n {
                0 => return Ok(None),
                n if n > REPORT_LEN && buf[0] == 0 => &buf[1..=REPORT_LEN],
                n => &buf[..n.min(REPORT_LEN)],
            };
            let mut report = [0u8; REPORT_LEN];
            report[..data.len()].copy_from_slice(data);
            Ok(Some(report))
        }
    }

    fn os_error(error: HidError) -> UsbError {
        UsbError::Os {
            detail: error.to_string(),
        }
    }
}

#[cfg(target_os = "linux")]
pub mod linux;
#[cfg(target_os = "linux")]
use linux as platform;

#[cfg(not(any(windows, target_os = "macos", target_os = "linux")))]
mod platform {
    use super::super::UsbError;
    use super::Opened;

    pub fn open_hub() -> Result<Opened, UsbError> {
        Err(UsbError::Os {
            detail: "USB is supported on Windows, macOS and Linux only".into(),
        })
    }
}

/// Classifies a `std::io::Error` from `hidapi`'s `windows-native` `CreateFileW`
/// open path into [`UsbError::PermissionDenied`], [`UsbError::Busy`],
/// [`UsbError::Gone`], or [`UsbError::Os`].
#[cfg(any(windows, target_os = "macos", test))]
fn classify_io_open_error(model: Model, error: &std::io::Error) -> UsbError {
    // Win32 raw error codes from CreateFileW (<winerror.h>):
    //   5    = ERROR_ACCESS_DENIED (mapped to ErrorKind::PermissionDenied)
    //   32   = ERROR_SHARING_VIOLATION
    //   33   = ERROR_LOCK_VIOLATION
    //   433  = ERROR_NO_SUCH_DEVICE
    //   1167 = ERROR_DEVICE_NOT_CONNECTED
    if error.kind() == std::io::ErrorKind::PermissionDenied {
        return UsbError::PermissionDenied {
            detail: format!(
                "the {} is on USB but the operating system denied permission to open it ({error})",
                model.name()
            ),
        };
    }
    if matches!(error.raw_os_error(), Some(32 | 33)) {
        return UsbError::Busy {
            detail: busy_open_detail(model, error),
        };
    }
    if error.kind() == std::io::ErrorKind::NotFound
        || matches!(error.raw_os_error(), Some(433 | 1167))
    {
        return UsbError::Gone;
    }
    UsbError::Os {
        detail: format!("cannot open the {}: {error}", model.name()),
    }
}

/// Classifies a `HidError::HidApiError` message from `hidapi`'s C backend
/// (`etc/hidapi/mac/hid.c` on macOS, or `etc/hidapi/windows/hid.c` if built
/// without `windows-native`).
#[cfg(any(windows, target_os = "macos", test))]
fn classify_hid_open_message(model: Model, message: &str) -> UsbError {
    let lower = message.to_ascii_lowercase();

    // macOS IOKit (<IOKit/IOReturn.h>, formatted by mac/hid.c as `(0x%08X) %s`):
    //   kIOReturnNotPermitted  = 0xE00002E2 ("(iokit/common) not permitted", e.g. TCC / Input Monitoring)
    //   kIOReturnNotPrivileged = 0xE00002C1 ("(iokit/common) privilege violation")
    // Windows C backend FormatMessageW for ERROR_ACCESS_DENIED: "Access is denied."
    if lower.contains("0xe00002e2")
        || lower.contains("0xe00002c1")
        || lower.contains("not permitted")
        || lower.contains("privilege violation")
        || lower.contains("access is denied")
    {
        return UsbError::PermissionDenied {
            detail: format!(
                "the {} is on USB but the operating system denied permission to open it \
                 (hidapi error: {message}); on macOS, check System Settings > Privacy & Security \
                 > Input Monitoring",
                model.name()
            ),
        };
    }

    // macOS IOKit:
    //   kIOReturnExclusiveAccess = 0xE00002C5 ("(iokit/common) exclusive access and device already open")
    //   kIOReturnBusy            = 0xE00002D5 ("(iokit/common) device busy")
    // Windows C backend FormatMessageW for ERROR_SHARING_VIOLATION: "being used by another process"
    if lower.contains("0xe00002c5")
        || lower.contains("0xe00002d5")
        || lower.contains("exclusive access")
        || lower.contains("device busy")
        || lower.contains("being used by another process")
    {
        return UsbError::Busy {
            detail: busy_open_detail(model, format_args!("hidapi error: {message}")),
        };
    }

    // macOS IOKit removal between hid_enumerate and hid_open_path:
    //   kIOReturnNoDevice    = 0xE00002C0 ("(iokit/common) no such device")
    //   kIOReturnNotAttached = 0xE00002D9 ("(iokit/common) device not attached")
    //   mac/hid.c:1042       = "hid_open_path: device mach entry not found with the given path"
    if lower.contains("0xe00002c0")
        || lower.contains("0xe00002d9")
        || lower.contains("no such device")
        || lower.contains("device not attached")
        || lower.contains("device mach entry not found")
    {
        return UsbError::Gone;
    }

    UsbError::Os {
        detail: format!("hidapi error: {message}"),
    }
}

#[cfg(any(windows, target_os = "macos", test))]
fn busy_open_detail(model: Model, cause: impl std::fmt::Display) -> String {
    format!(
        "the {} is on USB but could not be opened ({cause}); close any other program \
         that uses it, such as the Logitech Harmony software",
        model.name()
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hub_models_map_to_their_product_ids() {
        assert_eq!(Model::from_product_id(0xC129), Some(Model::Hub));
        assert_eq!(Model::from_product_id(0xC132), Some(Model::HubPro));
        // the touchscreen remote is not a Hub
        assert_eq!(Model::from_product_id(0xC12B), None);
    }

    #[test]
    fn macos_and_c_hidapi_open_messages_classify_permission_busy_gone_and_os() {
        for msg in [
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002E2) (iokit/common) not permitted",
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002C1) (iokit/common) privilege violation",
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002E2) unknown",
            "open_device: Access is denied.",
        ] {
            let err = classify_hid_open_message(Model::Hub, msg);
            assert!(
                matches!(err, UsbError::PermissionDenied { .. }),
                "expected PermissionDenied for {msg:?}, got {err:?}"
            );
            assert_eq!(crate::error::Error::from(err).exit_code(), 7);
        }

        for msg in [
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002C5) (iokit/common) exclusive access and device already open",
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002D5) (iokit/common) device busy",
            "open_device: The process cannot access the file because it is being used by another process.",
        ] {
            let err = classify_hid_open_message(Model::Hub, msg);
            assert!(
                matches!(err, UsbError::Busy { .. }),
                "expected Busy for {msg:?}, got {err:?}"
            );
            assert_eq!(crate::error::Error::from(err).exit_code(), 8);
        }

        for msg in [
            "hid_open_path: device mach entry not found with the given path",
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002C0) (iokit/common) no such device",
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002D9) (iokit/common) device not attached",
        ] {
            let err = classify_hid_open_message(Model::Hub, msg);
            assert!(
                matches!(err, UsbError::Gone),
                "expected Gone for {msg:?}, got {err:?}"
            );
            assert_eq!(crate::error::Error::from(err).exit_code(), 4);
        }

        let err = classify_hid_open_message(
            Model::HubPro,
            "hid_open_path: failed to open IOHIDDevice from mach entry: (0xE00002BC) (iokit/common) general error",
        );
        assert!(matches!(err, UsbError::Os { .. }), "got {err:?}");
        assert_eq!(crate::error::Error::from(err).exit_code(), 4);
    }

    #[test]
    fn windows_native_io_open_errors_classify_permission_busy_gone_and_os() {
        let denied = std::io::Error::new(std::io::ErrorKind::PermissionDenied, "Access is denied.");
        let err = classify_io_open_error(Model::Hub, &denied);
        assert!(matches!(err, UsbError::PermissionDenied { .. }));
        assert_eq!(crate::error::Error::from(err).exit_code(), 7);

        for code in [32, 33] {
            let sharing = std::io::Error::from_raw_os_error(code);
            let err = classify_io_open_error(Model::Hub, &sharing);
            assert!(
                matches!(err, UsbError::Busy { .. }),
                "expected Busy for raw code {code}, got {err:?}"
            );
            assert_eq!(crate::error::Error::from(err).exit_code(), 8);
        }

        let missing = std::io::Error::new(std::io::ErrorKind::NotFound, "not found");
        assert!(matches!(
            classify_io_open_error(Model::Hub, &missing),
            UsbError::Gone
        ));
        for code in [433, 1167] {
            let gone = std::io::Error::from_raw_os_error(code);
            assert!(matches!(
                classify_io_open_error(Model::Hub, &gone),
                UsbError::Gone
            ));
        }

        let other = std::io::Error::other("unexpected");
        let err = classify_io_open_error(Model::Hub, &other);
        assert!(matches!(err, UsbError::Os { .. }));
        assert_eq!(crate::error::Error::from(err).exit_code(), 4);
    }

    #[cfg(any(windows, target_os = "macos"))]
    #[test]
    fn platform_open_error_routes_hid_errors() {
        let perm = platform::open_error(
            Model::Hub,
            hidapi::HidError::HidApiError {
                message: "(0xE00002E2) (iokit/common) not permitted".to_owned(),
            },
        );
        assert!(matches!(perm, UsbError::PermissionDenied { .. }));

        let io_busy = platform::open_error(
            Model::Hub,
            hidapi::HidError::IoError {
                error: std::io::Error::from_raw_os_error(32),
            },
        );
        assert!(matches!(io_busy, UsbError::Busy { .. }));

        let empty = platform::open_error(Model::Hub, hidapi::HidError::HidApiErrorEmpty);
        assert!(matches!(empty, UsbError::Os { .. }));
    }
}
