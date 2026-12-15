#[cfg(not(any(feature = "smoke", feature = "suite")))]
#[allow(dead_code)]
#[path = "../../gpui-ios/src/hub/activities.rs"]
mod activities;
#[cfg(not(any(feature = "smoke", feature = "suite")))]
mod client;

#[cfg(all(target_os = "android", feature = "smoke"))]
#[path = "smoke.rs"]
mod ui;
#[cfg(all(target_os = "android", not(any(feature = "smoke", feature = "suite"))))]
mod ui;

#[cfg(all(target_os = "android", not(feature = "suite")))]
use gpui::{WindowOptions, prelude::*};

#[cfg(all(target_os = "android", not(feature = "suite")))]
#[unsafe(no_mangle)]
pub fn android_main(app: gpui_platform_android::AndroidApp) {
    gpui_platform_android::run_android_app(app, || {
        gpui_platform::application().run(|cx| {
            cx.open_window(WindowOptions::default(), |_, cx| {
                cx.new(|_| ui::Panel::default())
            })
            .detach_and_log_err(cx);
            cx.activate(true);
        })
    });
}

#[cfg(all(target_os = "android", feature = "suite"))]
mod suite;
