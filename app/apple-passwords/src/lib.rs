//! Explicit Password AutoFill for custom GPUI fields and the bundled local WebView.
//! The caller must check it is still displaying the original Hub before filling.
use futures_channel::oneshot;
use std::ffi::c_void;

pub const HELP: &str = "Save your Hub login in your password manager for https://harmony-ng.downwithmusk.ca/ or enter it manually.";

// Deliberately neither Debug nor serializable.
pub struct Credential {
    pub username: String,
    pub password: String,
}

type Response = Result<Option<Credential>, &'static str>;
type Completion = unsafe extern "C" fn(*mut c_void, i32, *const u8, usize, *const u8, usize);

extern "C" {
    fn hng_pick_password(context: *mut c_void, completion: Completion);
}

/// Request one login. Dismissal is a normal outcome. Dropping the future
/// discards a late result (for example after switching to another Hub).
pub async fn pick() -> Response {
    let (tx, rx) = oneshot::channel::<Response>();
    // SAFETY: the native main-queue picker completes exactly once on each path.
    unsafe { hng_pick_password(Box::into_raw(Box::new(tx)).cast(), complete) };
    rx.await.unwrap_or(Err(HELP))
}

unsafe extern "C" fn complete(
    context: *mut c_void,
    status: i32,
    user: *const u8,
    user_len: usize,
    password: *const u8,
    password_len: usize,
) {
    // SAFETY: context was allocated in pick(). NSData owns the two UTF-8
    // buffers for this call only. Copy by byte length, preserving all characters.
    let tx = unsafe { Box::from_raw(context.cast::<oneshot::Sender<Response>>()) };
    let result = match status {
        0 => Ok(None),
        1 if password_len > 0 && !password.is_null() && (user_len == 0 || !user.is_null()) => {
            let raw_user = if user_len == 0 {
                &[]
            } else {
                unsafe { std::slice::from_raw_parts(user, user_len) }
            };
            let raw_password = unsafe { std::slice::from_raw_parts(password, password_len) };
            match (
                std::str::from_utf8(raw_user),
                std::str::from_utf8(raw_password),
            ) {
                (Ok(username), Ok(password)) => Ok(Some(Credential {
                    username: username.into(),
                    password: password.into(),
                })),
                _ => Err(HELP),
            }
        }
        _ => Err(HELP),
    };
    let _ = tx.send(result);
}

#[cfg(test)]
mod tests {
    use super::*;

    fn receive(status: i32, username: &[u8], password: &[u8]) -> Response {
        let (tx, mut rx) = oneshot::channel::<Response>();
        let context = Box::into_raw(Box::new(tx)).cast();
        // Match NSData's possible nil pointer for a zero-length username.
        let user = if username.is_empty() {
            std::ptr::null()
        } else {
            username.as_ptr()
        };
        // SAFETY: both slices are valid throughout this single completion.
        unsafe {
            complete(
                context,
                status,
                user,
                username.len(),
                password.as_ptr(),
                password.len(),
            );
        }
        rx.try_recv().unwrap().unwrap()
    }

    #[test]
    fn password_only_fill_preserves_spaces_and_unicode() {
        let text = " 0✓ 🔒 ";
        let item = receive(1, b"", text.as_bytes()).unwrap().unwrap();
        assert!(item.username.is_empty());
        assert_eq!(item.password, text);
    }

    #[test]
    fn selected_account_is_returned_with_its_own_password() {
        let item = receive(1, b"operator", b"0123").unwrap().unwrap();
        assert_eq!(item.username, "operator");
        assert_eq!(item.password, "0123");
    }

    #[test]
    fn cancelled_or_invalid_results_never_fill() {
        assert!(matches!(receive(0, b"admin", b"discard"), Ok(None)));
        assert!(receive(-1, b"admin", b"discard").is_err());
        assert!(receive(1, b"admin", b"").is_err());
        assert!(receive(1, b"admin", &[0xff]).is_err());
        assert!(receive(1, &[0xff], b"discard").is_err());
    }
}
