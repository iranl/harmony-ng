//! Android supplies the HID interface. All framing, identification, status and
//! authenticated workflows stay in hng-core. No control transfer is retried here.
use super::{GlobalRef, JByteArray, JValue, with_host};
use hng_core::usb::{
    UsbError,
    client::Transport,
    device::{self, Model, Opened, OpenedRemote, RemoteModel, RemoteUsbError},
    frame::{REPORT_LEN, Report},
};
use std::time::Duration;

pub fn register() {
    device::register_android_usb(open, open_remote, count_remotes);
}

pub fn request_permission() {
    let _ = connect(true, false);
}

fn connect(prompt: bool, remote: bool) -> Result<(i32, GlobalRef), UsbError> {
    with_host(|env, host| {
        let usb = env
            .call_method(
                host,
                "openHid",
                "(ZZ)Lio/github/avias8/harmonyng/android/HubUsb;",
                &[JValue::Bool(prompt.into()), JValue::Bool(remote.into())],
            )?
            .l()?;
        let status = env.get_field(&usb, "status", "I")?.i()?;
        Ok((status, env.new_global_ref(usb)?))
    })
    .map_err(|_| UsbError::Os {
        detail: "Check the USB adapter and reconnect the device".into(),
    })
}

fn count_remotes() -> Result<usize, UsbError> {
    with_host(|env, host| env.call_method(host, "countRemoteHid", "()I", &[])?.i())
        .ok()
        .and_then(|n| usize::try_from(n).ok())
        .ok_or_else(|| UsbError::Os {
            detail: "Cannot read the Android USB device list".into(),
        })
}

fn open_remote() -> Result<OpenedRemote, RemoteUsbError> {
    let (status, handle) = connect(false, true)?;
    match status {
        0 | -5 => Err(RemoteUsbError::NotFound),
        -1 => Err(RemoteUsbError::Multiple),
        -2 => Err(RemoteUsbError::PermissionDenied {
            detail: "Android has not granted access to this remote.".into(),
        }),
        -4 => Err(RemoteUsbError::Busy {
            detail: "Close other USB apps and reconnect the remote.".into(),
        }),
        id => {
            let model = u16::try_from(id)
                .ok()
                .and_then(RemoteModel::from_product_id)
                .ok_or_else(|| UsbError::Os {
                    detail: "No unambiguous remote HID interface.".into(),
                })?;
            Ok(OpenedRemote {
                model,
                transport: Box::new(Hid(handle)),
            })
        }
    }
}

fn open() -> Result<Opened, UsbError> {
    let (status, handle) = connect(false, false)?;
    match status {
        0 | -5 => Err(UsbError::NotFound),
        -1 => Err(UsbError::Os { detail: "Connect only one Harmony Hub at a time".into() }),
        -2 => Err(UsbError::PermissionDenied {
            detail: "Choose Allow USB, then approve Android’s request for the connected Hub. Access ends when the cable is unplugged.".into()
        }),
        -4 => Err(UsbError::Busy { detail: "Close other USB apps and reconnect the Hub".into() }),
        id => {
            let model = u16::try_from(id).ok().and_then(Model::from_product_id)
                .ok_or_else(|| UsbError::Os { detail: "No unambiguous 64-byte Hub HID interface".into() })?;
            Ok(Opened { model, transport: Box::new(Hid(handle)) })
        }
    }
}

struct Hid(GlobalRef);
impl Drop for Hid {
    fn drop(&mut self) {
        let _ = with_host(|env, _| env.call_method(self.0.as_obj(), "close", "()V", &[])?.v());
    }
}
impl Transport for Hid {
    fn write_report(&mut self, report: &Report) -> Result<(), UsbError> {
        with_host(|env, _| {
            let data = env.byte_array_from_slice(report)?;
            env.call_method(self.0.as_obj(), "send", "([B)V", &[(&data).into()])?
                .v()
        })
        .map_err(|_| UsbError::Gone)
    }

    fn read_report(&mut self, timeout: Duration) -> Result<Option<Report>, UsbError> {
        let millis = timeout.as_millis().clamp(1, i32::MAX as _) as i32;
        let bytes = with_host(|env, _| {
            let data = env
                .call_method(self.0.as_obj(), "receive", "(I)[B", &[JValue::Int(millis)])?
                .l()?;
            if data.is_null() {
                return Ok(None);
            }
            env.convert_byte_array(JByteArray::from(data)).map(Some)
        })
        .map_err(|_| UsbError::Gone)?;
        bytes
            .map(|v| {
                v.try_into().map_err(|_| UsbError::Unexpected {
                    what: format!("Expected {REPORT_LEN} bytes from the Hub"),
                })
            })
            .transpose()
    }
}
