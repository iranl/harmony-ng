// macOS shares the native archive, local JSON preview and installation workflow.
use super::*;
use p::api::{Call, Method, TIMEOUT};
use std::ffi::{c_char, c_void, CStr, CString};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};
struct Sheet {
    slot: i32,
    link: Link,
    closed: Arc<AtomicBool>,
}
extern "C" {
    fn hng_device_library(
        slot: i32,
        handle: *mut c_void,
        request: unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char) -> *mut c_char,
        release: unsafe extern "C" fn(*mut c_void),
    );
    fn strdup(s: *const c_char) -> *mut c_char;
}

// LibrarySession retains the context through outstanding background calls.
// Responses are copied for the Swift caller to release with free().
unsafe extern "C" fn exchange(
    ptr: *mut c_void,
    route: *const c_char,
    body: *const c_char,
) -> *mut c_char {
    let sheet = &*ptr.cast::<Sheet>();
    let route = CStr::from_ptr(route).to_bytes();
    let (method, path) = if sheet.slot >= 0 {
        let routes = [
            ("/api/remote-mapping", "/api/remote-mapping-save"),
            ("/api/rf-mapping?slot=1", "/api/rf-mapping-save?slot=1"),
            ("/api/rf-mapping?slot=2", "/api/rf-mapping-save?slot=2"),
            ("/api/rf-mapping?slot=3", "/api/rf-mapping-save?slot=3"),
            ("/api/rf-mapping?slot=4", "/api/rf-mapping-save?slot=4"),
            ("/api/rf-mapping?slot=5", "/api/rf-mapping-save?slot=5"),
            ("/api/rf-mapping?slot=6", "/api/rf-mapping-save?slot=6"),
        ];
        let Some(&(get, save)) = routes.get(sheet.slot as usize) else {
            return std::ptr::null_mut();
        };
        match (route, body.is_null()) {
            (b"input-preview", false) => return hng_input_editor::hng_render_map(body),
            (b"inventory", true) => (Method::Get, "/api/inventory"),
            (b"activities", true) => (Method::Get, "/api/activities"),
            (b"plugins", true) => (Method::Get, "/api/plugins"),
            (b"status", true) => (Method::Get, "/api/status"),
            (b"bt-status", true) => (Method::Get, "/api/bt-status"),
            (b"rf/status", true) => (Method::Get, "/api/rf/status"),
            (_, true) if &get.as_bytes()[5..] == route => (Method::Get, get),
            (_, false) if &save.as_bytes()[5..] == route => (Method::Post, save),
            _ => return std::ptr::null_mut(),
        }
    } else {
        match (route, body.is_null()) {
            (b"inventory", true) => (Method::Get, "/api/inventory"),
            (b"activities", true) => (Method::Get, "/api/activities"),
            (b"device-save", false) => (Method::Post, "/api/device-save"),
            (b"commands-batch", false) => (Method::Post, "/api/commands-batch"),
            (b"activity-save", false) => (Method::Post, "/api/activity-save"),
            _ => return std::ptr::null_mut(),
        }
    };
    let body = if body.is_null() {
        None
    } else {
        let Ok(row @ Value::Object(_)) = serde_json::from_slice(CStr::from_ptr(body).to_bytes())
        else {
            return std::ptr::null_mut();
        };
        Some(row.to_string())
    };
    let reply = sheet
        .link
        .call(Call {
            method,
            path,
            body,
            timeout: TIMEOUT,
        })
        .unwrap_or_else(|e| serde_json::json!({"error":e}));
    CString::new(reply.to_string()).map_or(std::ptr::null_mut(), |s| strdup(s.as_ptr()))
}
unsafe extern "C" fn release(ptr: *mut c_void) {
    let sheet = Box::from_raw(ptr.cast::<Sheet>());
    sheet.closed.store(true, Ordering::Release);
}
impl Panel {
    pub(super) fn apple_sheet(&mut self, slot: i32, cx: &mut Context<Self>) {
        if self.busy.is_some() || self.link.demo {
            return;
        }
        let closed = Arc::new(AtomicBool::new(false));
        let context = Box::new(Sheet {
            slot,
            link: self.link.clone(),
            closed: closed.clone(),
        });
        unsafe { hng_device_library(slot, Box::into_raw(context).cast(), exchange, release) };
        cx.spawn(async move |this, cx| {
            while !closed.load(Ordering::Acquire) {
                cx.background_executor()
                    .timer(std::time::Duration::from_millis(250))
                    .await;
            }
            let _ = this.update(cx, |panel, cx| {
                panel.changed = true;
                panel.reload(cx)
            });
        })
        .detach();
    }
}
