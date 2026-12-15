//! Linux usbfs support for the Hub. Do not detach a kernel driver, select a different
//! configuration or change alternate settings to make a candidate appear to fit.
use std::time::Duration;

use nusb::descriptors::{ConfigurationDescriptor, TransferType};
use nusb::transfer::{Buffer, ControlOut, ControlType, In, Interrupt, Out, Recipient};
use nusb::{Endpoint, ErrorKind, Interface, MaybeFuture};

use super::super::client::{Client, Timeouts};
use super::super::frame::{Report, REPORT_LEN};
use super::super::UsbError;
use super::{Model, Opened, OpenedRemote, RemoteModel, RemoteUsbError, Transport, VENDOR_ID};
use crate::hub::status::WIFI_STATUS;

const WRITE_TIMEOUT: Duration = Duration::from_secs(5);
const CLASS_HID: u8 = 0x03;

/// Non-identifying properties of the one usable interface.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct HidInterface {
    pub number: u8,
    pub input: u8,
    /// None means HID SET_REPORT via endpoint zero.
    pub output: Option<u8>,
}

/// A support report has no free text from the device or OS. Do not add the
/// serial, unit ID, raw reports, Wi-Fi fields, local paths or network addresses.
#[derive(Debug, Default)]
pub struct UsbCheck {
    pub hubs: usize,
    pub model: Option<Model>,
    pub interface: Option<HidInterface>,
    pub result: CheckResult,
}

#[derive(Debug, Default, PartialEq, Eq, Clone, Copy)]
pub enum CheckResult {
    #[default]
    Enumeration,
    NotFound,
    Multiple,
    Open,
    Permission,
    Busy,
    Disconnected,
    Configuration,
    Unsupported,
    Ambiguous,
    Claim,
    Transfer,
    Timeout,
    Refused,
    InvalidReply,
    HarmonyNg,
    Stock,
    StockUnverified,
}

impl CheckResult {
    pub fn passed(self) -> bool {
        matches!(self, Self::HarmonyNg | Self::Stock | Self::StockUnverified)
    }
}

/// Read status files only. This is also the path used by the Linux Setup UI.
/// No opening for write, Wi-Fi provisioning, SSH or firmware commands.
pub fn check_usb() -> UsbCheck {
    let mut check = UsbCheck::default();
    let result = open(&mut check).and_then(|opened| {
        check.result = CheckResult::Transfer;
        probe(opened.model, opened.transport)
    });
    check.result = match result {
        Ok(system) => system,
        Err(UsbError::PermissionDenied { .. }) => CheckResult::Permission,
        Err(UsbError::Busy { .. }) => CheckResult::Busy,
        Err(UsbError::Gone) => CheckResult::Disconnected,
        Err(UsbError::NoAnswer { .. }) => CheckResult::Timeout,
        Err(UsbError::Refused { .. }) => CheckResult::Refused,
        Err(UsbError::Unexpected { .. } | UsbError::Incomplete { .. }) => CheckResult::InvalidReply,
        Err(_) => check.result,
    };
    check
}

fn probe(model: Model, transport: impl Transport) -> Result<CheckResult, UsbError> {
    let mut client = Client::with_timeouts(
        transport,
        Timeouts {
            open_and_read: Duration::from_secs(5),
            close: Duration::from_secs(1),
            ..Timeouts::default()
        },
    );
    let mut answered = false;
    for path in [WIFI_STATUS, "/sys/sysinfo", "/rf/deviceinfo"] {
        let bytes = match client.read_file_limited(path, 16 * 1024) {
            Ok(bytes) => bytes,
            Err(UsbError::Refused { .. }) => continue,
            Err(error) => return Err(error),
        };
        answered = true;
        let fields = crate::hub::status::key_values(&bytes);
        if path == WIFI_STATUS {
            if fields
                .iter()
                .any(|(k, v)| k == "firmware" && v == "harmony-ng")
            {
                return Ok(CheckResult::HarmonyNg);
            }
        } else if fields.iter().any(|(k, v)| {
            matches!(
                k.as_str(),
                "fw_ver" | "sw_version" | "fw_version" | "version" | "skin"
            ) && !v.is_empty()
        }) {
            let (system, unit) = crate::hub::status::stock_fields(&fields);
            let hub = crate::hub::status::HubStatus {
                model,
                system,
                unit,
                wifi: None,
                ssh_key: None,
            };
            return Ok(if hub.standard_stock_hub() {
                CheckResult::Stock
            } else {
                CheckResult::StockUnverified
            });
        }
    }
    Ok(if answered {
        CheckResult::InvalidReply
    } else {
        CheckResult::Refused
    })
}

fn select_interface(config: &ConfigurationDescriptor<'_>) -> Result<HidInterface, CheckResult> {
    let mut candidate = None;
    for alt in config.interface_alt_settings() {
        if alt.class() != CLASS_HID
            || alt.alternate_setting() != 0
            || alt.endpoints().count() != usize::from(alt.num_endpoints())
        {
            continue;
        }
        let mut input = None;
        let mut output = None;
        let mut valid = true;
        for ep in alt
            .endpoints()
            .filter(|ep| ep.transfer_type() == TransferType::Interrupt)
        {
            let addr = ep.address();
            let endpoint = if addr & 0x80 != 0 {
                &mut input
            } else {
                &mut output
            };
            if addr & 0x70 != 0
                || addr & 0x0f == 0
                || ep.max_packet_size() != REPORT_LEN
                || endpoint.replace(addr).is_some()
            {
                valid = false;
            }
        }
        if let (true, Some(input)) = (valid, input) {
            let interface = HidInterface {
                number: alt.interface_number(),
                input,
                output,
            };
            if candidate.replace(interface).is_some() {
                return Err(CheckResult::Ambiguous);
            }
        }
    }
    candidate.ok_or(CheckResult::Unsupported)
}

pub(super) fn open_hub() -> Result<Opened, UsbError> {
    open(&mut UsbCheck::default())
}

pub(super) fn remote_hid_count() -> Result<usize, UsbError> {
    Ok(nusb::list_devices()
        .wait()
        .map_err(os_error)?
        .filter(|info| {
            info.vendor_id() == VENDOR_ID
                && RemoteModel::from_product_id(info.product_id()).is_some()
        })
        .count())
}

pub(super) fn open_remote() -> Result<OpenedRemote, RemoteUsbError> {
    let found: Vec<_> = nusb::list_devices()
        .wait()
        .map_err(|e| RemoteUsbError::Usb(os_error(e)))?
        .filter(|info| info.vendor_id() == VENDOR_ID)
        .filter_map(|info| RemoteModel::from_product_id(info.product_id()).map(|m| (m, info)))
        .collect();
    let (model, info) = match found.as_slice() {
        [] => return Err(RemoteUsbError::NotFound),
        [(model, info)] => (*model, info),
        _ => return Err(RemoteUsbError::Multiple),
    };
    let transport = open_hid_transport(
        info,
        model.product_id(),
        model.name(),
        &mut UsbCheck::default(),
    )
    .map_err(|err| match err {
        UsbError::PermissionDenied { detail } => RemoteUsbError::PermissionDenied { detail },
        UsbError::Busy { detail } => RemoteUsbError::Busy { detail },
        other => RemoteUsbError::Usb(other),
    })?;
    Ok(OpenedRemote { model, transport })
}

fn open(check: &mut UsbCheck) -> Result<Opened, UsbError> {
    let found: Vec<_> = nusb::list_devices()
        .wait()
        .map_err(os_error)?
        .filter(|info| info.vendor_id() == VENDOR_ID)
        .filter_map(|info| Model::from_product_id(info.product_id()).map(|m| (m, info)))
        .collect();
    check.hubs = found.len();
    let (model, info) = match found.as_slice() {
        [] => {
            check.result = CheckResult::NotFound;
            return Err(UsbError::NotFound);
        }
        [(model, info)] => (*model, info),
        _ => {
            check.result = CheckResult::Multiple;
            return Err(UsbError::Os {
                detail: "Multiple Harmony Hubs detected. Connect only the Hub you want to use."
                    .into(),
            });
        }
    };
    check.model = Some(model);
    let transport = open_hid_transport(info, model.product_id(), model.name(), check)?;
    Ok(Opened { model, transport })
}

fn open_hid_transport(
    info: &nusb::DeviceInfo,
    expected_pid: u16,
    device_name: &str,
    check: &mut UsbCheck,
) -> Result<Box<dyn Transport>, UsbError> {
    check.result = CheckResult::Open;
    let device = info
        .open()
        .wait()
        .map_err(|error| open_error(device_name, error))?;
    // Recheck the opened descriptor, in case the USB address was reused.
    let desc = device.device_descriptor();
    if desc.vendor_id() != VENDOR_ID || desc.product_id() != expected_pid {
        return Err(UsbError::Gone);
    }
    check.result = CheckResult::Configuration;
    let config = device
        .active_configuration()
        .map_err(|error| UsbError::Os {
            detail: format!("cannot read the USB configuration: {error}"),
        })?;
    let hid = select_interface(&config).map_err(|reason| {
        check.result = reason;
        UsbError::Os {
            detail: "Expected one Harmony HID interface with 64-byte interrupt reports.".into(),
        }
    })?;
    check.interface = Some(hid);
    check.result = CheckResult::Claim;
    let interface = device
        .claim_interface(hid.number)
        .wait()
        .map_err(|e| open_error(device_name, e))?;
    if interface.get_alt_setting() != 0 {
        return Err(UsbError::Os {
            detail: "The Hub is using another USB interface setting.".into(),
        });
    }
    let input = interface
        .endpoint::<Interrupt, In>(hid.input)
        .map_err(|e| open_error(device_name, e))?;
    let output = hid
        .output
        .map(|addr| interface.endpoint::<Interrupt, Out>(addr))
        .transpose()
        .map_err(|e| open_error(device_name, e))?;
    Ok(Box::new(Usbfs {
        interface,
        input,
        output,
    }))
}

struct Usbfs {
    interface: Interface,
    input: Endpoint<Interrupt, In>,
    /// Without an OUT endpoint, reports go as SET_REPORT control requests.
    output: Option<Endpoint<Interrupt, Out>>,
}

impl Transport for Usbfs {
    fn write_report(&mut self, report: &Report) -> Result<(), UsbError> {
        let result = match self.output.as_mut() {
            Some(output) => {
                let done = output.transfer_blocking(Buffer::from(report.to_vec()), WRITE_TIMEOUT);
                done.status.map_err(transfer_error)?;
                if done.actual_len != REPORT_LEN {
                    return Err(UsbError::Unexpected {
                        what: "short USB write".into(),
                    });
                }
                Ok(())
            }
            None => self
                .interface
                .control_out(
                    ControlOut {
                        control_type: ControlType::Class,
                        recipient: Recipient::Interface,
                        request: 0x09, // SET_REPORT
                        value: 0x0200, // Output report, ID 0
                        index: u16::from(self.interface.interface_number()),
                        data: report,
                    },
                    WRITE_TIMEOUT,
                )
                .wait(),
        };
        result.map_err(transfer_error)
    }

    fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError> {
        // one IN transfer stays pending between calls, so a report that
        // arrives after a timeout is kept for the next read
        if self.input.pending() == 0 {
            self.input.submit(Buffer::new(REPORT_LEN));
        }
        let Some(done) = self.input.wait_next_complete(timeout) else {
            return Ok(None);
        };
        done.status.map_err(transfer_error)?;
        if done.actual_len != REPORT_LEN {
            return Err(UsbError::Unexpected {
                what: "short USB read".into(),
            });
        }
        let mut report = [0u8; REPORT_LEN];
        report.copy_from_slice(&done.buffer[..REPORT_LEN]);
        Ok(Some(report))
    }
}

fn open_error(device_name: &str, error: nusb::Error) -> UsbError {
    match error.kind() {
        ErrorKind::PermissionDenied => UsbError::PermissionDenied {
            detail: format!(
                "the {device_name} is on USB but this user may not open it: add the udev rule of \
                 docs/FIRST_INSTALL_HUB.md (Prerequisites, Linux), then reconnect the Hub"
            ),
        },
        ErrorKind::Busy => UsbError::Busy {
            detail: format!("another program holds the {device_name} ({error})"),
        },
        ErrorKind::Disconnected => UsbError::Gone,
        _ => os_error(error),
    }
}

fn transfer_error(error: nusb::transfer::TransferError) -> UsbError {
    match error {
        nusb::transfer::TransferError::Disconnected => UsbError::Gone,
        other => UsbError::Os {
            detail: format!("USB transfer failed: {other}"),
        },
    }
}

fn os_error(error: nusb::Error) -> UsbError {
    UsbError::Os {
        detail: error.to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::usb::client::fake::FakeHub;

    // The 046d:c129 configuration recorded in tests/test_hid_usbfs.py.
    const HUB: &[u8] = &[
        9, 2, 41, 0, 1, 1, 4, 0x80, 250, 9, 4, 0, 0, 2, 3, 0, 0, 5, 9, 0x21, 0, 1, 0, 1, 0x22, 33,
        0, 7, 5, 0x81, 3, 64, 0, 1, 7, 5, 2, 3, 64, 0, 1,
    ];

    fn select(bytes: &[u8]) -> Result<HidInterface, CheckResult> {
        select_interface(&ConfigurationDescriptor::new(bytes).unwrap())
    }

    #[test]
    fn selects_the_hubs_actual_interface_and_endpoints() {
        let mut bytes = HUB.to_vec();
        assert_eq!(
            select(&bytes),
            Ok(HidInterface {
                number: 0,
                input: 0x81,
                output: Some(2)
            })
        );
        bytes[11] = 2;
        bytes[29] = 0x83;
        bytes[37] = 2; // Bulk OUT is not for HID reports.
        assert_eq!(
            select(&bytes),
            Ok(HidInterface {
                number: 2,
                input: 0x83,
                output: None
            })
        );
        bytes.truncate(34);
        bytes[2] = 34;
        bytes[13] = 1;
        assert_eq!(select(&bytes).unwrap().output, None);
    }

    #[test]
    fn skips_non_hid_and_inactive_settings_and_rejects_ambiguity() {
        let mut bytes = HUB.to_vec();
        bytes[2] += 32;
        bytes[4] = 2;
        bytes.extend_from_slice(&HUB[9..]);
        bytes[43] = 1;
        bytes[61] = 0x83;
        bytes[68] = 4;
        assert_eq!(select(&bytes), Err(CheckResult::Ambiguous));
        bytes[14] = 2;
        assert_eq!(select(&bytes).unwrap().number, 1);
        bytes[14] = 3;
        bytes[12] = 1;
        assert_eq!(select(&bytes).unwrap().number, 1);
        bytes[44] = 1;
        assert_eq!(select(&bytes), Err(CheckResult::Unsupported));
    }

    #[test]
    fn rejects_incomplete_descriptors_wrong_sizes_and_duplicate_directions() {
        for (index, bad) in [
            (13, 3),
            (14, 0xff),
            (29, 0x80),
            (29, 0x91),
            (30, 2),
            (31, 8),
            (36, 0x82),
            (38, 1),
        ] {
            let mut bytes = HUB.to_vec();
            bytes[index] = bad;
            assert_eq!(select(&bytes), Err(CheckResult::Unsupported));
        }
    }

    #[test]
    fn distinguishes_status_from_refusal_garbage_and_oversize() {
        assert_eq!(
            probe(
                Model::Hub,
                FakeHub::with_file(WIFI_STATUS, b"firmware,harmony-ng\nssid,private")
            )
            .unwrap(),
            CheckResult::HarmonyNg
        );
        assert_eq!(
            probe(
                Model::Hub,
                FakeHub::with_file("/sys/sysinfo", b"fw_ver,4.15.330\nserial_number,private")
            )
            .unwrap(),
            CheckResult::StockUnverified
        );
        let stock = || {
            FakeHub::with_file(
                "/sys/sysinfo",
                b"fw_ver,4.15.330\0skin,97\0serial_number,12345678901234-123456\0",
            )
        };
        assert_eq!(probe(Model::Hub, stock()).unwrap(), CheckResult::Stock);
        assert_eq!(
            probe(Model::HubPro, stock()).unwrap(),
            CheckResult::StockUnverified
        );
        assert_eq!(
            probe(Model::Hub, FakeHub::default()).unwrap(),
            CheckResult::Refused
        );
        assert_eq!(
            probe(Model::Hub, FakeHub::with_file(WIFI_STATUS, b"garbage")).unwrap(),
            CheckResult::InvalidReply
        );
        assert!(matches!(
            probe(Model::Hub, FakeHub::with_file(WIFI_STATUS, &vec![0; 16385])),
            Err(UsbError::Unexpected { .. })
        ));
    }
}
