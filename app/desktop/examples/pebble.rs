//! Fictional Hub only. No network, account, downloads or file handling.
use gpui::{
    prelude::*, px, size, App, Bounds, Focusable, TitlebarOptions, WindowBounds, WindowOptions,
};
use hng_desktop_views::pebble::{ConnectApp, Hub, HubCheck};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};

struct Demo {
    mode: Option<String>,
    checked: AtomicBool,
}

impl HubCheck for Demo {
    fn selected(&self) -> Option<Hub> {
        if self.mode.as_deref() == Some("--unavailable") {
            return None;
        }
        Some(Hub {
            generation: 1,
            unit_id: "fixture-1".into(),
            name: "Demo Hub".into(),
            host: "studio-demo.local".into(),
            ip: [192, 168, 20, 40].into(),
            port: 8089,
            sign_in_required: self.mode.as_deref() != Some("--open-hub"),
        })
    }

    fn confirm(&self, _: &Hub) -> Option<Hub> {
        let mut result = self.selected()?;
        let checked_once = self.checked.swap(true, Ordering::Relaxed);
        if self.mode.as_deref() == Some("--changed")
            || (checked_once && self.mode.as_deref() == Some("--changed-on-copy"))
        {
            result.unit_id = "fixture-2".into();
        }
        Some(result)
    }
}

fn main() {
    let source = Arc::new(Demo {
        mode: std::env::args().nth(1),
        checked: AtomicBool::new(false),
    });
    gpui_platform::application().run(move |cx: &mut App| {
        let bounds = Bounds::centered(None, size(px(650.), px(565.)), cx);
        cx.open_window(
            WindowOptions {
                titlebar: Some(TitlebarOptions {
                    title: Some("Harmony-NG Setup Preview".into()),
                    ..Default::default()
                }),
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                window_min_size: Some(size(px(390.), px(460.))),
                ..Default::default()
            },
            move |window, cx| {
                cx.new(|cx| {
                    let view = ConnectApp::new(source, cx);
                    window.focus(&view.focus_handle(cx), cx);
                    view
                })
            },
        )
        .detach_and_log_err(cx);
        cx.on_window_closed(|cx, _| cx.quit()).detach();
        cx.activate(true);
    });
}
