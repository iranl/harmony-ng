//! Android services shared by Setup and Companion.
use jni::{
    objects::{GlobalRef, JByteArray, JObject, JValue},
    JNIEnv, JavaVM, NativeMethod,
};
use std::{
    path::PathBuf,
    sync::atomic::{AtomicI64, Ordering},
    sync::{Mutex, OnceLock},
};
use zeroize::Zeroizing;

pub mod handset;
pub mod owner;
pub mod semantics;
pub mod usb;
pub mod vault;
static FILES: OnceLock<PathBuf> = OnceLock::new();
static VM: OnceLock<JavaVM> = OnceLock::new();
static HOST: Mutex<Option<GlobalRef>> = Mutex::new(None);
type Reply = Zeroizing<Vec<u8>>;
static REQUEST: Mutex<Option<(i64, async_channel::Sender<Reply>)>> = Mutex::new(None);
static BACK: Mutex<Option<async_channel::Sender<()>>> = Mutex::new(None);
static NEXT: AtomicI64 = AtomicI64::new(1);

pub struct Switch;

/// # Safety
/// Both pointers must come from the currently running NativeActivity. Promote
/// its Activity reference before leaving android_main's initialization phase.
pub unsafe fn initialize(
    dir: Option<PathBuf>,
    vm: *mut std::ffi::c_void,
    activity: *mut std::ffi::c_void,
) -> jni::errors::Result<()> {
    if let Some(path) = dir.filter(|path| path.is_absolute()) {
        let _ = FILES.set(path);
    }
    let vm = JavaVM::from_raw(vm.cast())?;
    let mut env = vm.attach_current_thread()?;
    let host = JObject::from_raw(activity.cast());
    let class = env.get_object_class(&host)?;
    env.register_native_methods(
        class,
        &[
            NativeMethod {
                name: "navigateBack".into(),
                sig: "()V".into(),
                fn_ptr: navigate_back as *mut std::ffi::c_void,
            },
            NativeMethod {
                name: "controlAction".into(),
                sig: "(JII)V".into(),
                fn_ptr: semantics::perform as *mut std::ffi::c_void,
            },
            NativeMethod {
                name: "complete".into(),
                sig: "(J[B)V".into(),
                fn_ptr: complete as *mut std::ffi::c_void,
            },
        ],
    )?;
    let global = env.new_global_ref(&host)?;
    drop(env);
    let _ = VM.set(vm);
    *HOST.lock().unwrap_or_else(|e| e.into_inner()) = Some(global);
    Ok(())
}

pub fn shutdown() {
    semantics::close();
    BACK.lock().unwrap_or_else(|e| e.into_inner()).take();
    HOST.lock().unwrap_or_else(|e| e.into_inner()).take();
    REQUEST.lock().unwrap_or_else(|e| e.into_inner()).take();
}
pub fn files() -> Option<PathBuf> {
    FILES.get().cloned()
}

#[derive(Debug)]
pub struct Unavailable;

/// A bounded local frame also covers background workers already attached to ART.
/// Never include exception messages (potentially sensitive user input) in logs.
fn with_host<T>(
    call: impl FnOnce(&mut JNIEnv, &JObject) -> jni::errors::Result<T>,
) -> Result<T, Unavailable> {
    let mut env = VM
        .get()
        .ok_or(Unavailable)?
        .attach_current_thread()
        .map_err(|_| Unavailable)?;
    let host = HOST
        .lock()
        .map_err(|_| Unavailable)?
        .clone()
        .ok_or(Unavailable)?;
    env.with_local_frame(32, |env| call(env, host.as_obj()))
        .map_err(|_| {
            let _ = env.exception_clear();
            Unavailable
        })
}

extern "system" fn complete(env: JNIEnv, _: JObject, id: i64, bytes: JByteArray) {
    let Ok(mut request) = REQUEST.lock() else {
        return;
    };
    if request.as_ref().is_some_and(|(active, _)| *active == id) {
        if let Some((_, tx)) = request.take() {
            if !bytes.is_null() {
                if let Ok(value) = env.convert_byte_array(bytes) {
                    let _ = tx.try_send(Zeroizing::new(value));
                } else {
                    let _ = env.exception_clear();
                }
            }
        }
    }
}

/// Only one OS dialog can own focus. On cancel/destruction dropping the sender
/// releases the waiting view. Stale results cannot enter another field.
pub async fn interact(action: &str, label: &str, initial: &[u8]) -> Option<Reply> {
    let id = NEXT.fetch_add(1, Ordering::Relaxed);
    let (tx, rx) = async_channel::bounded(1);
    {
        let mut request = REQUEST.lock().ok()?;
        if request.is_some() {
            return None;
        }
        *request = Some((id, tx));
    }
    let sent = with_host(|env, host| {
        let mode = env.new_string(action)?;
        let label = env.new_string(label)?;
        let input = env.byte_array_from_slice(initial)?;
        env.call_method(
            host,
            "interact",
            "(JLjava/lang/String;Ljava/lang/String;[B)V",
            &[
                JValue::Long(id),
                (&mode).into(),
                (&label).into(),
                (&input).into(),
            ],
        )?
        .v()
    });
    if sent.is_err() {
        REQUEST.lock().ok()?.take();
        return None;
    }
    rx.recv().await.ok()
}

extern "system" fn navigate_back(_: JNIEnv, _: JObject) {
    if let Ok(back) = BACK.lock() {
        if let Some(tx) = back.as_ref() {
            let _ = tx.try_send(());
        }
    }
}

pub fn back_events() -> async_channel::Receiver<()> {
    let (tx, rx) = async_channel::bounded(1);
    *BACK.lock().unwrap_or_else(|e| e.into_inner()) = Some(tx);
    let _ = with_host(|env, host| env.call_method(host, "listenForBack", "()V", &[])?.v());
    rx
}

pub fn tap_feedback() {
    let _ = with_host(|env, host| env.call_method(host, "tapFeedback", "()V", &[])?.v());
}

pub fn keep_awake(enabled: bool) {
    let _ = with_host(|env, host| {
        env.call_method(host, "keepAwake", "(Z)V", &[JValue::Bool(enabled.into())])?
            .v()
    });
}

pub fn minimize() {
    let _ = with_host(|env, host| env.call_method(host, "minimizePanel", "()V", &[])?.v());
}

pub fn open(url: &str) {
    let _ = with_host(|env, host| {
        let text = env.new_string(url)?;
        env.call_method(host, "openPage", "(Ljava/lang/String;)V", &[(&text).into()])?
            .v()
    });
}

pub fn paste() -> Option<String> {
    with_host(|env, host| {
        let result = env
            .call_method(host, "pasteText", "()Ljava/lang/String;", &[])?
            .l()?;
        let string = jni::objects::JString::from(result);
        let text: String = env.get_string(&string)?.into();
        Ok(text)
    })
    .ok()
    .filter(|text| !text.is_empty())
}

pub fn copy(text: &str) -> bool {
    with_host(|env, host| {
        let text = env.new_string(text)?;
        env.call_method(host, "copyText", "(Ljava/lang/String;)Z", &[(&text).into()])?
            .z()
    })
    .unwrap_or(false)
}

pub fn hint(message: &str) {
    let _ = with_host(|env, host| {
        let value = env.new_string(message)?;
        env.call_method(host, "hint", "(Ljava/lang/String;)V", &[(&value).into()])?
            .v()
    });
}

pub fn example() -> Option<String> {
    with_host(|env, host| {
        let result = env
            .call_method(host, "example", "()Ljava/lang/String;", &[])?
            .l()?;
        let string = jni::objects::JString::from(result);
        let name: String = env.get_string(&string)?.into();
        Ok(name)
    })
    .ok()
    .filter(|name| !name.is_empty())
}
