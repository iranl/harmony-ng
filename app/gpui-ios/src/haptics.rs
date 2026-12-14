//! A short vibration on a key press, where the device has one (docs/UI_DESIGN.md 10.1).

#[cfg(target_os = "ios")]
mod imp {
    use std::cell::OnceCell;

    use objc2::MainThreadMarker;
    use objc2::rc::Retained;
    use objc2_ui_kit::{UIImpactFeedbackGenerator, UIImpactFeedbackStyle};

    thread_local! {
        static LIGHT: OnceCell<Retained<UIImpactFeedbackGenerator>> = const { OnceCell::new() };
    }

    pub fn tap() {
        // Key handlers run on the main thread; anywhere else, no vibration.
        let Some(mtm) = MainThreadMarker::new() else {
            return;
        };
        LIGHT.with(|cell| {
            // iOS 17.5 prefers a generator bound to a view; this one works from iOS 15 on.
            #[allow(deprecated)]
            let generator = cell.get_or_init(|| {
                UIImpactFeedbackGenerator::initWithStyle(mtm.alloc(), UIImpactFeedbackStyle::Light)
            });
            generator.impactOccurred();
            // Readies the Taptic Engine for the next press, which is likely soon.
            generator.prepare();
        });
    }
}

#[cfg(not(target_os = "ios"))]
mod imp {
    pub fn tap() {}
}

pub use imp::tap;
