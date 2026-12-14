//! Native device picker. Only a small set of Hub routes can cross this bridge.
//! No local authentication material is passed to the public catalog clients.
use super::{Context, HngApp, Hub};
use serde_json::{Value, json};
use std::ffi::{CStr, CString, c_char, c_void};

struct Session {
    hub: Hub,
    slot: Option<u8>,
    finished: async_channel::Sender<()>,
}

unsafe extern "C" {
    fn hng_device_library(
        slot: i32,
        handle: *mut c_void,
        request: unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char) -> *mut c_char,
        release: unsafe extern "C" fn(*mut c_void),
    );
}

unsafe extern "C" fn request(
    session: *mut c_void,
    route: *const c_char,
    body: *const c_char,
) -> *mut c_char {
    // SAFETY: LibrarySession keeps the boxed Session alive for the entire call.
    let session = unsafe { &*session.cast::<Session>() };
    let hub = &session.hub;
    let route = unsafe { CStr::from_ptr(route) }.to_str().unwrap_or("");
    let response = if let Some(slot) = session.slot {
        let path = |suffix: &str| {
            if slot == 0 {
                format!("remote-mapping{suffix}")
            } else {
                format!("rf-mapping{suffix}?slot={slot}")
            }
        };
        match (route, body.is_null()) {
            ("input-preview", false) => return unsafe { hng_input_editor::hng_render_map(body) },
            ("status" | "activities" | "inventory" | "bt-status" | "rf/status", true) => {
                hub.get(&format!("/api/{route}"))
            }
            ("plugins", true) => match hub.get("/api/plugins") {
                Err(crate::hub::HubError::Status(404, _)) => {
                    Ok(serde_json::json!({"plugins":[],"unsupported":true}))
                }
                result => result,
            },
            (_, true) if route == path("") => hub.get(&format!("/api/{route}")),
            (_, false) if route == path("-save") => {
                let Ok(fields @ Value::Object(_)) =
                    serde_json::from_slice(unsafe { CStr::from_ptr(body) }.to_bytes())
                else {
                    return std::ptr::null_mut();
                };
                hub.post(&format!("/api/{route}"), fields)
            }
            _ => return std::ptr::null_mut(),
        }
    } else {
        match (route, body.is_null()) {
            ("inventory" | "activities", true) => hub.get(&format!("/api/{route}")),
            ("device-save" | "commands-batch" | "activity-save", false) => {
                let data = unsafe { CStr::from_ptr(body) }.to_bytes();
                let Ok(fields @ Value::Object(_)) = serde_json::from_slice(data) else {
                    return std::ptr::null_mut();
                };
                hub.post(&format!("/api/{route}"), fields)
            }
            _ => return std::ptr::null_mut(),
        }
    };
    let value = response.unwrap_or_else(|error| json!({"error":error.to_string()}));
    let Ok(text) = CString::new(value.to_string()) else {
        return std::ptr::null_mut();
    };
    // Swift releases the result with free().
    unsafe { libc::strdup(text.as_ptr()) }
}

unsafe extern "C" fn release(session: *mut c_void) {
    // SAFETY: exactly once from LibrarySession.deinit after all requests finish.
    let session = unsafe { Box::from_raw(session.cast::<Session>()) };
    let _ = session.finished.try_send(());
}

impl HngApp {
    pub(super) fn open_library(&mut self, cx: &mut Context<Self>) {
        self.open_native_sheet(None, cx);
    }

    pub(super) fn open_native_sheet(&mut self, slot: Option<u8>, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        if self.login.as_ref().is_some_and(|l| l.role != "admin") {
            return;
        }
        let (finished, rx) = async_channel::bounded(1);
        let session = Box::into_raw(Box::new(Session {
            hub,
            finished,
            slot,
        }));
        // GPUI click handlers run on the main thread.
        unsafe { hng_device_library(slot.map_or(-1, i32::from), session.cast(), request, release) };
        self.tasks.push(cx.spawn(async move |this, cx| {
            let _ = rx.recv().await;
            let _ = this.update(cx, |this, cx| this.reload(true, cx));
        }));
    }
}
