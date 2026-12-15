use gpui::{Window, div, prelude::*, rgb};

#[derive(Default)]
pub struct Panel(u32);

impl Render for Panel {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        div()
            .size_full()
            .flex()
            .flex_col()
            .items_center()
            .justify_center()
            .gap_5()
            .bg(rgb(0x101928))
            .text_color(rgb(0xf3f8ff))
            .child(div().text_3xl().child("Harmony-NG"))
            .child("GPUI on Android  /  Input check")
            .child(
                div()
                    .id("test")
                    .px_8()
                    .py_5()
                    .rounded_xl()
                    .bg(rgb(0x51dec1))
                    .text_color(rgb(0x102531))
                    .text_xl()
                    .on_click(cx.listener(|this, _, _, cx| {
                        this.0 += 1;
                        cx.notify();
                    }))
                    .child(format!("Select  ·  {}", self.0)),
            )
    }
}
