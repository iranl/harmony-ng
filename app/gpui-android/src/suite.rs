//! One window. Switch only from a home screen so in-flight workflows keep their owner.
use gpui::{App, Context, Entity, Window, WindowOptions, prelude::*};
use hng_android_platform::Switch;
use hng_companion::HngApp;
use hng_setup::Setup;

enum Suite {
    Companion(Entity<HngApp>),
    Setup(Entity<Setup>),
}

impl Suite {
    fn new(window: &mut Window, cx: &mut Context<Self>) -> Self {
        hng_android_platform::semantics::install(window, cx);
        let back = hng_android_platform::back_events();
        cx.spawn(async move |this, cx| {
            while back.recv().await.is_ok() {
                if this
                    .update(cx, |suite, cx| match suite {
                        Suite::Companion(view) => view.update(cx, |v, cx| v.android_back(cx)),
                        Suite::Setup(view) => view.update(cx, |v, cx| v.android_back(cx)),
                    })
                    .is_err()
                {
                    break;
                }
            }
        })
        .detach();
        let root = cx.weak_entity();
        cx.on_app_lifecycle(move |phase, cx| {
            let _ = root.update(cx, |suite, cx| {
                if let Suite::Companion(view) = suite {
                    view.update(cx, |v, cx| v.android_lifecycle(phase, cx));
                }
            });
        })
        .detach();
        Self::companion(window, cx)
    }

    fn companion(window: &mut Window, cx: &mut Context<Self>) -> Self {
        let view = cx.new(|cx| HngApp::new(window, cx));
        cx.subscribe_in(&view, window, |this, _, _: &Switch, window, cx| {
            *this = Self::setup(window, cx);
            cx.notify();
        })
        .detach();
        Self::Companion(view)
    }

    fn setup(window: &mut Window, cx: &mut Context<Self>) -> Self {
        let view = cx.new(|cx| Setup::new(window, cx));
        cx.subscribe_in(&view, window, |this, _, _: &Switch, window, cx| {
            *this = Self::companion(window, cx);
            cx.notify();
        })
        .detach();
        Self::Setup(view)
    }
}

impl Render for Suite {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        hng_android_platform::semantics::root(match self {
            Self::Companion(view) => view.clone().into_any_element(),
            Self::Setup(view) => view.clone().into_any_element(),
        })
    }
}

#[unsafe(no_mangle)]
pub fn android_main(app: gpui_platform_android::AndroidApp) {
    // SAFETY: these pointers belong to android-activity for this invocation.
    let _ = unsafe {
        hng_android_platform::initialize(
            app.internal_data_path(),
            app.vm_as_ptr(),
            app.activity_as_ptr(),
        )
    };
    hng_android_platform::usb::register();
    hng_android_platform::owner::register();
    gpui_platform_android::run_android_app(app, || {
        gpui_platform::application()
            .with_assets(hng_companion::Assets)
            .run(|cx: &mut App| {
                hng_companion::bind_keys(cx);
                hng_setup::bind_keys(cx);
                // An Android document picker or keyboard can briefly take focus.
                // GPUI's demand-driven Android backend has no schedule_frame()
                // retry for throttled frames. Paint results on the first wake.
                let options = WindowOptions {
                    inactive_frame_interval: None,
                    ..WindowOptions::default()
                };
                cx.open_window(options, |window, cx| cx.new(|cx| Suite::new(window, cx)))
                    .detach_and_log_err(cx);
                cx.activate(true);
            })
    });
    hng_android_platform::shutdown();
}
