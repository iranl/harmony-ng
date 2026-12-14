//! Native Devices and Remotes setup, shared by both desktop applications.
#[cfg(target_os = "macos")]
mod apple;
mod archive;
mod input;
mod io;
mod network;
mod view;
use crate::text_field::TextField;
use archive::{Item, Profile};
use gpui::{prelude::*, Context, Entity, EventEmitter, Window};
use hng_core::hub::{
    plugins::{self as p, Entry, OnHub},
    remotes::{self as r, Remote},
};
pub use io::{supplement_memory, Link};
use io::{Catalog, Hands, Result};
use serde_json::Value;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Area {
    Devices,
    Remotes,
}
pub enum Event {
    Close,

    Map(Remote),
}
impl EventEmitter<Event> for Panel {}

#[derive(Clone)]
enum Action {
    Delete(Value),
    Unpair(Remote, String),
    Install(Entry),
    Remove(Entry),
    Activate(p::BundledAction),
    Pair(bool),
}
impl Action {
    fn run(self, link: &Link) -> Result<&'static str> {
        Ok(match self {
            Self::Delete(row) => {
                link.delete(&row)?;
                "Device removed. Its plugin stays installed."
            }
            Self::Unpair(remote, identity) => {
                link.unpair(&remote, &identity)?;
                "Remote unpaired."
            }
            Self::Install(entry) => {
                link.plugins(&entry, false)?;
                "Plugin installation verified."
            }
            Self::Remove(entry) => {
                link.plugins(&entry, true)?;
                "Plugin removed."
            }
            Self::Activate(action) => {
                link.activate(action)?;
                "Remote plugin ready. Choose Pair remote to continue."
            }
            Self::Pair(sony) => {
                link.pair(sony)?;
                "Remote paired and verified."
            }
        })
    }
}
#[derive(Default)]
enum Screen {
    #[default]
    Overview,
    Plugins,
    Brands(Vec<Item>),
    Models(Item, Vec<Item>),
    Review(Profile, Vec<bool>),
    Network(Box<network::Form>),
    Input(Box<input::Editor>),
    Confirm(Box<Action>),
}
pub struct Panel {
    link: Link,
    area: Area,
    setup: bool,
    hub: String,
    screen: Screen,
    query: Entity<TextField>,
    name: Entity<TextField>,
    devices: Option<Vec<Value>>,
    hands: Option<Hands>,
    catalog: Option<Catalog>,
    busy: Option<&'static str>,
    problem: Option<String>,
    notice: Option<String>,
    changed: bool,
    wide: bool,
    height: f32,
    show_usage: bool,
    loading_catalog: bool,
    generation: u64,
    model_list: Option<(Item, Vec<Item>)>,
}
impl Panel {
    pub fn new(link: Link, area: Area, setup: bool, hub: String, cx: &mut Context<Self>) -> Self {
        Self::open(link, area, setup, hub, None, cx)
    }
    pub fn open(
        link: Link,
        area: Area,
        setup: bool,
        hub: String,
        remote: Option<Remote>,
        cx: &mut Context<Self>,
    ) -> Self {
        let query = cx.new(|cx| TextField::new("Filter list", "Search by name", cx));
        cx.observe(&query, |_, _, cx| cx.notify()).detach();
        let mut panel = Self {
            link,
            area,
            setup,
            hub,
            screen: Screen::Overview,
            query,
            name: cx.new(|cx| TextField::new("Name on this Hub", "Device name", cx)),
            devices: None,
            hands: None,
            catalog: None,
            busy: None,
            problem: None,
            notice: None,
            changed: false,
            wide: true,
            height: 800.,
            show_usage: false,
            loading_catalog: false,
            generation: 0,
            model_list: None,
        };
        if let Some(remote) = remote {
            panel.map_input(remote, cx)
        } else {
            panel.reload(cx)
        }
        panel
    }
    pub fn changed(&self) -> bool {
        self.changed
    }
    pub fn demo_devices(&self) -> Option<Vec<Value>> {
        self.link.demo.then(|| self.devices.clone()).flatten()
    }
    pub fn demo_remotes(&self) -> Option<r::Remotes> {
        if self.link.demo {
            Some(self.hands.as_ref()?.list.clone())
        } else {
            None
        }
    }
    pub fn snapshot(&self) -> Option<(OnHub, Vec<Entry>)> {
        self.catalog
            .as_ref()
            .map(|c| (c.installed.clone(), c.entries.clone()))
    }
    fn work<T: Send + 'static>(
        &mut self,
        caption: &'static str,
        cx: &mut Context<Self>,
        run: impl FnOnce(Link) -> Result<T> + Send + 'static,
        done: impl FnOnce(&mut Self, T, &mut Context<Self>) + 'static,
    ) {
        if self.busy.is_some() {
            return;
        }
        self.busy = Some(caption);
        self.problem = None;
        let link = self.link.clone();
        cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { run(link) })
                .await;
            let _ = this.update(cx, |this, cx| {
                this.busy = None;
                match result {
                    Ok(value) => done(this, value, cx),
                    Err(message) => this.problem = Some(message),
                }
                cx.notify()
            });
        })
        .detach();
        cx.notify();
    }
    fn reload(&mut self, cx: &mut Context<Self>) {
        self.screen = Screen::Overview;
        self.devices = None;
        self.hands = None;
        self.catalog = None;
        self.generation += 1;
        let generation = self.generation;
        self.loading_catalog = true;
        self.work(
            "Reading this Hub…",
            cx,
            |link| {
                let status = link.pin_panel()?;
                Ok((io::inventory(&link).ok(), link.remotes().ok(), status))
            },
            move |this, (rows, hands, status), cx| {
                this.devices = rows;
                this.hands = hands;
                // Marketplace can take seconds when offline. Don't stall local management.
                let link = this.link.clone();
                cx.spawn(async move |panel, cx| {
                    let result = cx
                        .background_executor()
                        .spawn(async move { link.catalog_for(Some(&status)).ok() })
                        .await;
                    let _ = panel.update(cx, |s, cx| {
                        if generation == s.generation {
                            s.catalog = result;
                            s.loading_catalog = false;
                            cx.notify()
                        }
                    });
                })
                .detach();
            },
        );
    }
    fn go(&mut self, screen: Screen, cx: &mut Context<Self>) {
        if !matches!(screen, Screen::Review(..)) {
            self.model_list = None
        }
        self.screen = screen;
        self.query.update(cx, |f, cx| f.set_text("", cx));
        self.notice = None;
        self.problem = None;
        cx.notify()
    }
    fn browse(&mut self, brand: Option<Item>, cx: &mut Context<Self>) {
        let selected = brand.clone();
        self.work(
            "Reading the Harmony IR Archive…",
            cx,
            move |link| archive::browse(brand.as_ref(), link.demo),
            move |this, rows, cx| {
                this.go(
                    match selected {
                        Some(b) => Screen::Models(b, rows),
                        None => Screen::Brands(rows),
                    },
                    cx,
                )
            },
        );
    }
    fn select(&mut self, brand: Item, model: Item, cx: &mut Context<Self>) {
        self.work(
            "Checking infrared commands…",
            cx,
            move |link| Profile::lookup(&brand, &model, link.demo),
            |this, p, cx| {
                this.name.update(cx, |f, cx| {
                    f.set_text(&format!("{} {}", p.brand, p.model), cx)
                });
                let selected = vec![true; p.commands.len()];
                if let Screen::Models(brand, items) = std::mem::take(&mut this.screen) {
                    this.model_list = Some((brand, items))
                }
                this.go(Screen::Review(p, selected), cx)
            },
        );
    }
    fn install_ir(&mut self, cx: &mut Context<Self>) {
        let Screen::Review(p, include) = &self.screen else {
            return;
        };
        let mut plan = p.clone();
        plan.commands = p
            .commands
            .iter()
            .zip(include)
            .filter(|(_, keep)| **keep)
            .map(|(cmd, _)| cmd.clone())
            .collect();
        let name = self.name.read(cx).text().to_string();
        self.changed = true;
        self.work(
            "Adding and verifying commands…",
            cx,
            move |link| plan.install(&link, &name),
            |this, _, cx| {
                this.complete(
                    "Device and commands verified. Use Companion to map remote buttons.",
                    cx,
                )
            },
        );
    }
    fn complete(&mut self, notice: &str, cx: &mut Context<Self>) {
        self.changed = true;
        self.go(Screen::Overview, cx);
        self.notice = Some(notice.into());
        self.reload(cx)
    }
    fn confirm(&mut self, action: Action, cx: &mut Context<Self>) {
        self.go(Screen::Confirm(Box::new(action)), cx);
    }
    fn apply(&mut self, cx: &mut Context<Self>) {
        let Screen::Confirm(action) = &self.screen else {
            return;
        };
        let action = action.clone();
        let message = match *action {
            Action::Pair(true) => "Listening for the PS3 remote… Hold START and ENTER.",
            Action::Pair(false) => "Searching for a Harmony remote…",
            Action::Install(_) => "Installing and checking the plugin…",
            _ => "Checking the saved configuration…",
        };
        self.changed = true;
        self.work(
            message,
            cx,
            move |link| action.run(&link),
            |this, msg, cx| this.complete(msg, cx),
        )
    }
}
impl Render for Panel {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        self.height = window.viewport_size().height.into();
        self.wide = window.viewport_size().width >= gpui::px(780.);
        self.view(cx)
    }
}

#[cfg(test)]
mod tests;
