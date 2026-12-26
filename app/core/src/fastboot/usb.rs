//! Fastboot over USB: U-Boot-NG's USB download gadget (18d1:4ee0), one interface of class 0xff,
//! subclass 0x42, protocol 0x03 with a bulk IN and a bulk OUT endpoint.
//!
//! nusb opens it on Linux (usbfs: the udev rule of docs/FIRST_INSTALL_HUB.md, or root), macOS
//! (no driver needed) and Windows (WinUSB, which U-Boot-NG asks Windows for with its Microsoft
//! OS descriptors).

use std::time::Duration;

use nusb::descriptors::TransferType;
use nusb::transfer::{Buffer, Bulk, In, Out, TransferError};
use nusb::{Endpoint, ErrorKind, Interface, MaybeFuture};

use super::{FastbootError, Transport};

/// U-Boot-NG's `CONFIG_USB_GADGET_VENDOR_NUM`.
pub const VENDOR_ID: u16 = 0x18d1;
/// U-Boot-NG's `CONFIG_USB_GADGET_PRODUCT_NUM`.
pub const PRODUCT_ID: u16 = 0x4ee0;

const CLASS: u8 = 0xff;
const SUBCLASS: u8 = 0x42;
const PROTOCOL: u8 = 0x03;
/// The data of a download goes in pieces of this size, as the Android fastboot tool sends it
/// on Linux.
const WRITE_PIECE: usize = 16 * 1024;
const WRITE_TIMEOUT: Duration = Duration::from_secs(10);

/// A device in fastboot on USB, as listed before it is opened.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Found {
    /// The bus and port path, to tell several devices apart.
    pub location: String,
    /// The product string, such as `USB download gadget`.
    pub product: Option<String>,
}

/// The U-Boot-NG devices in fastboot on USB.
pub fn list() -> Result<Vec<Found>, FastbootError> {
    Ok(devices()?
        .iter()
        .map(|info| Found {
            location: location(info),
            product: info.product_string().map(str::to_owned),
        })
        .collect())
}

/// Whether the Hub's own system runs on the USB port `location` (as [`list`] gives it): its USB
/// device (046d:c129, or c132 on some Hubs) appears there once Linux runs, after `continue`. Only
/// that port counts: a screen remote can have the same ids.
pub fn hub_system_at(location: &str) -> bool {
    nusb::list_devices()
        .wait()
        .map(|mut found| {
            found.any(|info| {
                info.vendor_id() == 0x046d
                    && matches!(info.product_id(), 0xc129 | 0xc132)
                    && self::location(&info) == location
            })
        })
        .unwrap_or(false)
}

/// Whether a screen remote's own system runs on the USB port `location`: the RNDIS gadget of its
/// Linux 6.18 system (0525:a4a2, build/kernel6_remote/usb_gadget.sh) appears there after `continue`.
pub fn remote_system_at(location: &str) -> bool {
    nusb::list_devices()
        .wait()
        .map(|mut found| {
            found.any(|info| {
                info.vendor_id() == 0x0525
                    && info.product_id() == 0xa4a2
                    && self::location(&info) == location
            })
        })
        .unwrap_or(false)
}

fn devices() -> Result<Vec<nusb::DeviceInfo>, FastbootError> {
    match nusb::list_devices().wait() {
        Ok(found) => Ok(found
            .filter(|info| info.vendor_id() == VENDOR_ID && info.product_id() == PRODUCT_ID)
            .collect()),
        // no USB at all (a container): nothing found
        Err(error) if error.kind() == ErrorKind::NotFound => Ok(Vec::new()),
        Err(error) => Err(FastbootError::Os(format!(
            "cannot list the USB devices: {error}"
        ))),
    }
}

fn location(info: &nusb::DeviceInfo) -> String {
    let ports = info
        .port_chain()
        .iter()
        .map(u8::to_string)
        .collect::<Vec<_>>()
        .join(".");
    format!("usb:{}-{ports}", info.bus_id())
}

/// An open fastboot session over USB.
pub struct Usb {
    _interface: Interface,
    input: Endpoint<Bulk, In>,
    output: Endpoint<Bulk, Out>,
}

impl Usb {
    /// Opens the one U-Boot-NG device in fastboot on USB.
    pub fn open() -> Result<Self, FastbootError> {
        let found = devices()?;
        let info =
            match found.as_slice() {
                [] => return Err(FastbootError::NotFound(
                    "no Hub in fastboot found on USB: connect it with a micro-USB data cable and \
                     start it with Pair held (the light turns amber)"
                        .into(),
                )),
                [info] => info,
                _ => {
                    return Err(FastbootError::BadRequest(format!(
                        "{} Hubs in fastboot are on USB: connect only the one to repair",
                        found.len()
                    )))
                }
            };
        let device = info.open().wait().map_err(open_error)?;
        let config = device.active_configuration().map_err(|error| {
            FastbootError::Os(format!("cannot read the USB configuration: {error}"))
        })?;
        let mut chosen = None;
        for alt in config.interface_alt_settings() {
            if alt.class() != CLASS || alt.subclass() != SUBCLASS || alt.protocol() != PROTOCOL {
                continue;
            }
            let mut input = None;
            let mut output = None;
            for ep in alt
                .endpoints()
                .filter(|ep| ep.transfer_type() == TransferType::Bulk)
            {
                if ep.address() & 0x80 != 0 {
                    input = Some(ep.address());
                } else {
                    output = Some(ep.address());
                }
            }
            if let (Some(input), Some(output)) = (input, output) {
                chosen = Some((alt.interface_number(), input, output));
                break;
            }
        }
        let (number, input, output) = chosen.ok_or_else(|| {
            FastbootError::Protocol(
                "the device has no fastboot interface with bulk endpoints".into(),
            )
        })?;
        let interface = device.claim_interface(number).wait().map_err(open_error)?;
        let input = interface.endpoint::<Bulk, In>(input).map_err(open_error)?;
        let output = interface
            .endpoint::<Bulk, Out>(output)
            .map_err(open_error)?;
        Ok(Self {
            _interface: interface,
            input,
            output,
        })
    }
}

impl Transport for Usb {
    fn write(&mut self, data: &[u8]) -> Result<(), FastbootError> {
        for piece in data.chunks(WRITE_PIECE) {
            let done = self
                .output
                .transfer_blocking(Buffer::from(piece.to_vec()), WRITE_TIMEOUT);
            match done.status {
                Ok(()) => {}
                Err(TransferError::Cancelled) => {
                    return Err(FastbootError::NoAnswer {
                        what: "a USB write".into(),
                        limit: WRITE_TIMEOUT,
                    })
                }
                Err(error) => return Err(transfer_error(error)),
            }
            if done.actual_len != piece.len() {
                return Err(FastbootError::Protocol(format!(
                    "the device took {} of {} bytes",
                    done.actual_len,
                    piece.len()
                )));
            }
        }
        Ok(())
    }

    fn read(&mut self, timeout: Duration) -> Result<Vec<u8>, FastbootError> {
        // one IN transfer stays pending between calls, so an answer that arrives after a timeout
        // is the next one read
        if self.input.pending() == 0 {
            let len = self.input.max_packet_size().max(64);
            self.input.submit(Buffer::new(len));
        }
        let Some(done) = self.input.wait_next_complete(timeout) else {
            return Err(FastbootError::NoAnswer {
                what: "an answer".into(),
                limit: timeout,
            });
        };
        done.status.map_err(transfer_error)?;
        Ok(done.buffer[..done.actual_len].to_vec())
    }

    fn max_write(&self) -> usize {
        // the transport splits it further; a large piece keeps the progress calls few
        256 * 1024
    }
}

fn open_error(error: nusb::Error) -> FastbootError {
    match error.kind() {
        ErrorKind::PermissionDenied => FastbootError::PermissionDenied(
            "a Hub in fastboot is on USB but this user may not open it: on Linux add the udev \
             rule for 18d1:4ee0 of docs/FIRST_INSTALL_HUB.md, then reconnect the Hub"
                .into(),
        ),
        ErrorKind::Busy => FastbootError::Busy(format!(
            "another program holds the Hub in fastboot (an Android fastboot or adb?): {error}"
        )),
        ErrorKind::Disconnected => FastbootError::Gone,
        _ => FastbootError::Os(format!("cannot open the Hub in fastboot: {error}")),
    }
}

fn transfer_error(error: TransferError) -> FastbootError {
    match error {
        // Linux reports a device that leaves while it answers (it restarts, or starts another
        // boot loader from `oem run:bootm`) as a protocol error (EPROTO), not as gone
        TransferError::Disconnected | TransferError::Fault => FastbootError::Gone,
        other => FastbootError::Os(format!("USB transfer failed: {other}")),
    }
}
