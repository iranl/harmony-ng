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

/// A touchscreen remote model, by its stock USB HID product id.
#[derive(Debug, Clone, Copy, PartialEq, Eq, serde::Serialize)]
#[serde(rename_all = "snake_case")]
pub enum RemoteModel {
    /// Standard Harmony touchscreen remote (`046D:C12B`).
    Remote,
    /// Harmony Pro touchscreen remote (`046D:C132`).
    RemotePro,
}

impl RemoteModel {
    /// The stock touchscreen remote models, in lookup order.
    pub const REMOTES: [RemoteModel; 2] = [RemoteModel::Remote, RemoteModel::RemotePro];

    /// The USB product id.
    pub fn product_id(self) -> u16 {
        match self {
            Self::Remote => 0xC12B,
            Self::RemotePro => 0xC132,
        }
    }

    /// The remote model for a product id.
    pub fn from_product_id(product_id: u16) -> Option<Self> {
        Self::REMOTES
            .into_iter()
            .find(|m| m.product_id() == product_id)
    }

    /// The name shown to people.
    pub fn name(self) -> &'static str {
        match self {
            Self::Remote => "Harmony Touchscreen Remote",
            Self::RemotePro => "Harmony Pro Touchscreen Remote",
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

/// A touchscreen remote opened over USB HID.
pub struct OpenedRemote {
    /// Which model answered.
    pub model: RemoteModel,
    /// The reports of the device.
    pub transport: Box<dyn Transport>,
}

/// Failure while finding or opening a touchscreen remote over USB HID.
#[derive(Debug, thiserror::Error)]
pub enum RemoteUsbError {
    #[error("no Harmony touchscreen remote found on USB")]
    NotFound,
    #[error("multiple Harmony touchscreen remotes detected on USB")]
    Multiple,
    #[error("{detail}")]
    PermissionDenied { detail: String },
    #[error("{detail}")]
    Busy { detail: String },
    #[error(transparent)]
    Usb(#[from] UsbError),
}

/// Opens one Hub. Refuses to guess when multiple Hubs are connected.
pub fn open_hub() -> Result<Opened, UsbError> {
    platform::open_hub()
}

/// Opens one touchscreen remote over USB HID. Refuses to guess when multiple remotes are connected.
pub fn open_remote() -> Result<OpenedRemote, RemoteUsbError> {
    platform::open_remote()
}

/// Returns how many stock touchscreen HID devices are currently present on USB.
pub fn remote_hid_count() -> Result<usize, UsbError> {
    platform::remote_hid_count()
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
    use super::{Model, Opened, OpenedRemote, RemoteModel, RemoteUsbError, Transport, VENDOR_ID};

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
        let device = info.open_device(&api).map_err(|error| UsbError::Busy {
            detail: format!(
                "the {} is on USB but could not be opened ({error}); close any other program \
                 that uses it, such as the Logitech Harmony software",
                model.name()
            ),
        })?;
        Ok(Opened {
            model,
            transport: Box::new(Hid(device)),
        })
    }

    pub fn open_remote() -> Result<OpenedRemote, RemoteUsbError> {
        let api = HidApi::new().map_err(|e| RemoteUsbError::Usb(os_error(e)))?;
        let found: Vec<_> = api
            .device_list()
            .filter(|info| info.vendor_id() == VENDOR_ID)
            .filter_map(|info| RemoteModel::from_product_id(info.product_id()).map(|m| (m, info)))
            .collect();
        let Some(&(model, info)) = found.first() else {
            return Err(RemoteUsbError::NotFound);
        };
        if found.len() != 1 {
            return Err(RemoteUsbError::Multiple);
        }
        let device = info.open_device(&api).map_err(|error| RemoteUsbError::Busy {
            detail: format!(
                "the {} is on USB but could not be opened ({error}); close any other program \
                 that uses it, such as the Logitech Harmony software",
                model.name()
            ),
        })?;
        Ok(OpenedRemote {
            model,
            transport: Box::new(Hid(device)),
        })
    }

    pub fn remote_hid_count() -> Result<usize, UsbError> {
        let api = HidApi::new().map_err(os_error)?;
        Ok(api
            .device_list()
            .filter(|info| {
                info.vendor_id() == VENDOR_ID
                    && RemoteModel::from_product_id(info.product_id()).is_some()
            })
            .count())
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
    use super::{Opened, OpenedRemote, RemoteUsbError};

    pub fn open_hub() -> Result<Opened, UsbError> {
        Err(UsbError::Os {
            detail: "USB is supported on Windows, macOS and Linux only".into(),
        })
    }

    pub fn open_remote() -> Result<OpenedRemote, RemoteUsbError> {
        Err(RemoteUsbError::Usb(UsbError::Os {
            detail: "USB is supported on Windows, macOS and Linux only".into(),
        }))
    }

    pub fn remote_hid_count() -> Result<usize, UsbError> {
        Err(UsbError::Os {
            detail: "USB is supported on Windows, macOS and Linux only".into(),
        })
    }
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
    fn remote_models_map_to_their_product_ids() {
        assert_eq!(
            RemoteModel::from_product_id(0xC12B),
            Some(RemoteModel::Remote)
        );
        assert_eq!(
            RemoteModel::from_product_id(0xC132),
            Some(RemoteModel::RemotePro)
        );
        assert_eq!(RemoteModel::from_product_id(0xC129), None);
    }
}
