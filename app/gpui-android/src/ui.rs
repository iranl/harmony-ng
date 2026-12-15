use crate::client::{self, ResultPage};
use gpui::{Window, div, prelude::*, px, rgb};
use std::net::Ipv4Addr;

const MINT: u32 = 0x69ead0;
const MUTED: u32 = 0xa3b7d3;

#[derive(Default)]
pub struct Panel {
    hub: Option<usize>,
    page: Option<ResultPage>,
    selected: Option<usize>,
    generation: u64,
}

fn row(n: usize, name: String, note: String, selected: bool) -> gpui::Stateful<gpui::Div> {
    div()
        .id(("row", n))
        .flex()
        .items_center()
        .gap_4()
        .px_4()
        .min_h(px(74.))
        .rounded_xl()
        .bg(rgb(if selected { 0x194743 } else { 0x1b2a40 }))
        .hover(|s| s.bg(rgb(0x263f57)))
        .child(
            div()
                .flex()
                .items_center()
                .justify_center()
                .size(px(40.))
                .rounded_full()
                .bg(rgb(0x102032))
                .text_color(rgb(MINT))
                .child(format!("{:02}", n + 1)),
        )
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .flex_col()
                .child(div().text_lg().truncate().child(name))
                .child(div().text_sm().text_color(rgb(MUTED)).child(note)),
        )
        .child(
            div()
                .text_2xl()
                .text_color(rgb(MINT))
                .child(if selected { "−" } else { "›" }),
        )
}

impl Panel {
    fn open(&mut self, index: usize, addr: Option<Ipv4Addr>, cx: &mut Context<Self>) {
        self.hub = Some(index);
        self.generation += 1;
        self.selected = None;
        self.page = None;
        let generation = self.generation;
        if let Some(ip) = addr {
            cx.spawn(async move |this, cx| {
                let page = cx.background_spawn(async move { client::load(ip) }).await;
                let _ = this.update(cx, |this, cx| {
                    if generation == this.generation {
                        this.page = Some(page);
                        cx.notify();
                    }
                });
            })
            .detach();
        } else {
            self.page = Some(client::demo());
        }
        cx.notify();
    }
}

impl Render for Panel {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let targets = client::targets();
        let compact = window.viewport_size().width < px(470.);
        let name = |i: usize| {
            if i == targets.len() {
                "Demo room"
            } else if i == 0 {
                "Living Room"
            } else {
                "Theatre"
            }
        };
        let mut body = div()
            .id("content")
            .flex_1()
            .overflow_y_scroll()
            .flex()
            .flex_col()
            .gap_3();
        let title;
        if let Some(i) = self.hub {
            title = name(i);
            let addr = targets.get(i).copied();
            body = body.child(
                div()
                    .text_color(rgb(MINT))
                    .text_sm()
                    .child(if addr.is_some() {
                        "ACTIVITIES   /   READ ONLY"
                    } else {
                        "ACTIVITIES   /   SAMPLE DATA"
                    }),
            );
            match self.page.as_ref() {
                Some(ResultPage::List(items)) => {
                    if items.is_empty() {
                        body = body.child("No activities configured.");
                    }
                    for (j, item) in items.iter().enumerate() {
                        let chosen = self.selected == Some(j);
                        let count = item.device_ids.len();
                        let note = if chosen {
                            format!(
                                "{}   ·   {} device{}",
                                item.icon.as_deref().unwrap_or("Activity"),
                                count,
                                if count == 1 { "" } else { "s" }
                            )
                        } else {
                            "View details".into()
                        };
                        body = body.child(
                            row(j, item.name.clone(), note, chosen)
                                .flex_none()
                                .on_click(cx.listener(move |this, _, _, cx| {
                                    this.selected = (!chosen).then_some(j);
                                    cx.notify();
                                })),
                        );
                    }
                }
                None => body = body.child("Contacting Hub…"),
                Some(page) => {
                    let (heading, message) = match page {
                        ResultPage::Locked => (
                            "Sign-in required",
                            "The Hub answered HTTP 401. This read-only preview does not send credentials.",
                        ),
                        ResultPage::Offline => {
                            ("Hub unavailable", "Check the Hub and your local network.")
                        }
                        _ => (
                            "Unexpected response",
                            "The Hub did not return a valid activity list.",
                        ),
                    };
                    body = body
                        .child(
                            div()
                                .bg(rgb(0x1b2a40))
                                .p_5()
                                .rounded_xl()
                                .flex()
                                .flex_col()
                                .gap_2()
                                .child(div().text_xl().child(heading))
                                .child(div().text_color(rgb(MUTED)).child(message)),
                        )
                        .child(
                            div()
                                .id("retry")
                                .flex()
                                .items_center()
                                .justify_center()
                                .h(px(52.))
                                .rounded_lg()
                                .text_color(rgb(0x0d2133))
                                .bg(rgb(MINT))
                                .child("Check again")
                                .on_click(
                                    cx.listener(move |this, _, _, cx| this.open(i, addr, cx)),
                                ),
                        );
                }
            }
        } else {
            title = "Your Hubs";
            for (i, addr) in targets.iter().copied().map(Some).chain([None]).enumerate() {
                let note = if addr.is_some() {
                    "Local network  ·  Read only"
                } else {
                    "Explore sample activities"
                };
                body = body.child(
                    row(i, name(i).into(), note.into(), false)
                        .flex_none()
                        .on_click(cx.listener(move |this, _, _, cx| this.open(i, addr, cx))),
                );
            }
        }
        div()
            .size_full()
            .bg(rgb(0x0d1625))
            .text_color(rgb(0xf4f8ff))
            .flex()
            .items_center()
            .justify_center()
            .child(
                div()
                    .size_full()
                    .max_w(px(700.))
                    .flex()
                    .flex_col()
                    .gap_3()
                    .p(px(if compact { 16. } else { 24. }))
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .justify_between()
                            .h(px(48.))
                            .flex_none()
                            .child(div().text_color(rgb(MINT)).text_lg().child("Harmony-NG"))
                            .child(
                                div()
                                    .text_color(rgb(MUTED))
                                    .text_sm()
                                    .child("GPUI   /   ANDROID"),
                            ),
                    )
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .justify_between()
                            .flex_none()
                            .h(px(50.))
                            .child(div().text_3xl().child(title))
                            .when(self.hub.is_some(), |d| {
                                d.child(
                                    div()
                                        .id("back")
                                        .rounded_lg()
                                        .bg(rgb(0x23364e))
                                        .flex()
                                        .items_center()
                                        .justify_center()
                                        .h(px(48.))
                                        .px_4()
                                        .child("‹  Hubs")
                                        .on_click(cx.listener(|this, _, _, cx| {
                                            this.generation += 1;
                                            this.hub = None;
                                            this.page = None;
                                            cx.notify();
                                        })),
                                )
                            }),
                    )
                    .child(body),
            )
    }
}
