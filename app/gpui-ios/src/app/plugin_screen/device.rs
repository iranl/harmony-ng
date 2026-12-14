//! Device setup. Freeze the endpoint while a challenge or a save is outstanding.
use super::*;
use hng_plugins::pair::{
    self, AppleTvTarget, Next,
    apple_tv::{Choice, Inventory},
};
use plugins::Checked;
use serde_json::{Map, Value};

type Input = Entity<TextInput>;
type Config = Map<String, Value>;

pub(super) fn input(hint: &str, secret: bool, cx: &mut Context<HngApp>) -> Input {
    let kind = if secret {
        TextContentType::Password
    } else {
        TextContentType::Unspecified
    };
    cx.new(|cx| TextInput::new(hint, kind, cx))
}

pub(super) struct Form {
    index: usize,
    entry: Entry,
    name: Input,
    fields: Vec<Input>,
    code: Input,
    inventory: Option<Inventory>,
    target: Option<AppleTvTarget>,
    host: String,
    config: Config,
    stage: Stage,
    problem: Option<&'static str>,
}

enum Stage {
    Loading,
    Edit,
    Working,
    Pin,
    Ready,
    Saving,
    Refresh,
}

fn valid_pin(id: &str, code: &str) -> bool {
    !code.is_empty()
        && (id != "apple-tv" || (code.len() == 4 && code.bytes().all(|b| b.is_ascii_digit())))
}

impl Form {
    pub(super) fn new(index: usize, entry: Entry, cx: &mut Context<HngApp>) -> Self {
        let (_, def) = entry.device_setup().unwrap();
        let name = input("Device name", false, cx);
        name.update(cx, |f, cx| {
            f.set_text(
                if def.display_name.is_empty() {
                    entry.name()
                } else {
                    &def.display_name
                },
                cx,
            )
        });
        let fields = def
            .config_fields
            .iter()
            .map(|field| {
                let hint = if entry.id() == "apple-tv" && field.key == "port" {
                    "Automatic"
                } else {
                    field.placeholder.as_deref().unwrap_or(&field.label)
                };
                input(hint, field.secret(), cx)
            })
            .collect();
        Self {
            index,
            entry,
            name,
            fields,
            code: input("Pairing code", true, cx),
            inventory: None,
            target: None,
            host: String::new(),
            config: Config::new(),
            stage: Stage::Edit,
            problem: None,
        }
    }

    #[cfg(all(target_os = "ios", target_abi = "sim", debug_assertions))]
    pub(super) fn preview_new(&mut self) {
        self.target = Some(AppleTvTarget::parse("bedroom.local", "").unwrap());
        self.stage = Stage::Ready;
    }

    pub(super) fn loaded(&mut self, result: Checked<Inventory>) {
        match result {
            Ok(inv) => {
                self.inventory = Some(inv);
                self.stage = Stage::Edit;
            }
            Err(e) => {
                self.problem = Some(e);
                self.stage = Stage::Refresh;
            }
        }
    }

    pub(super) fn reuse(&mut self, target: AppleTvTarget) {
        if !matches!(self.stage, Stage::Edit) {
            return;
        }
        let Some(inv) = &self.inventory else { return };
        if !inv.saved().any(|(_, t)| t == target) {
            return;
        }
        self.problem = None;
        self.target = Some(target);
        self.stage = Stage::Ready;
    }

    fn prepare(&mut self, cx: &mut Context<HngApp>, pairing: bool) -> Checked<()> {
        let (plugin, def) = self.entry.device_setup().ok_or("Refresh the library.")?;
        let typed: Vec<_> = def
            .config_fields
            .iter()
            .zip(&self.fields)
            .map(|(field, f)| (field.key.clone(), f.read(cx).text()))
            .collect();
        self.config = def.config(&typed);
        let get = |key: &str| {
            typed
                .iter()
                .find(|(k, _)| k == key)
                .map(|(_, v)| v.trim())
                .unwrap_or("")
        };
        self.host = def
            .host_field()
            .map(|f| get(&f.key))
            .unwrap_or("")
            .to_string();
        if self.entry.id() == "apple-tv" {
            let target = AppleTvTarget::parse(&self.host, get("port"))?;
            let inv = self.inventory.as_ref().ok_or("Refresh the device list.")?;
            inv.choices(&target)?;
            self.target = Some(target);
        }
        if pairing && plugin.pairing().is_some_and(|s| s.needs_host()) && self.host.is_empty() {
            return Err("Enter the device address.");
        }
        Ok(())
    }

    fn challenge(&mut self, cx: &mut Context<HngApp>) -> Checked<(hng_plugins::api::Call, bool)> {
        let submitted = matches!(self.stage, Stage::Pin);
        if !submitted {
            self.prepare(cx, true)?;
        }
        let (plugin, _) = self.entry.device_setup().ok_or("Check the plugin.")?;
        let spec = plugin.pairing().ok_or("Pairing unavailable.")?;
        let code = self.code.read(cx).text();
        self.code.update(cx, |f, cx| f.set_text("", cx));
        let code = code.trim();
        if submitted && !valid_pin(self.entry.id(), code) {
            return Err("Enter the code exactly as displayed, including any leading zeros.");
        }
        let call = if let Some(target) = &self.target {
            target.request(spec, submitted.then_some(code))
        } else if submitted {
            pair::pin(self.entry.id(), spec, &self.host, code)
        } else {
            pair::start(self.entry.id(), spec, &self.host)
        };
        Ok((call, submitted))
    }

    fn view_edit(&self, mut body: Div, cx: &mut Context<HngApp>) -> Div {
        let (plugin, def) = self.entry.device_setup().unwrap();
        if let Some(inv) = &self.inventory {
            for (i, (name, target)) in inv.saved().enumerate() {
                body = body.child(
                    card()
                        .child(row_title(format!("{} · {}", name, target.address())))
                        .child(
                            ui::button(("saved-tv", i), "Use saved connection", Tone::Tonal)
                                .on_click(cx.listener(move |this, _: &ClickEvent, _, cx| {
                                    if let Some(f) = &mut this.plugins.form {
                                        f.reuse(target.clone());
                                        cx.notify()
                                    }
                                })),
                        ),
                );
            }
        }
        let mut fields = card()
            .child(row_title(if self.inventory.is_some() {
                "New connection"
            } else {
                "Device details"
            }))
            .child(self.name.clone());
        for (field, input) in def.config_fields.iter().zip(&self.fields) {
            let label = if self.inventory.is_some() && field.key == "port" {
                "Port (optional)"
            } else if self.inventory.is_some() && field.key == "mac" {
                "Wake-on-LAN address (optional)"
            } else if field.label.is_empty() {
                &field.key
            } else {
                &field.label
            };
            fields = fields
                .child(ui::subtitle(label.to_owned()))
                .child(input.clone());
        }
        if let Some(spec) = plugin.pairing() {
            if self.inventory.is_none()
                && let Some(info) = &spec.instructions
            {
                fields = fields.child(ui::subtitle(info.clone()))
            }
            fields = fields.child(
                ui::button(
                    "pair-device",
                    if self.inventory.is_some() {
                        "Request four-digit PIN"
                    } else {
                        "Start pairing"
                    },
                    Tone::Filled,
                )
                .on_click(cx.listener(|this, _: &ClickEvent, w, cx| {
                    w.dismiss_virtual_keyboard();
                    this.pair_device(cx)
                })),
            );
        }
        if self.inventory.is_none() && !pair::must_pair(plugin.pairing()) {
            fields = fields.child(save_button(0, "Add device", None, cx));
        }
        body.child(fields)
    }

    pub(super) fn view(&self, cx: &mut Context<HngApp>) -> Div {
        let mut body = heading(
            self.entry.name().to_string(),
            if self.inventory.is_some() {
                if matches!(self.stage, Stage::Edit) {
                    "Wake your Apple TV, then choose a connection."
                } else {
                    "Keep your infrared device and button assignments, or use a separate Apple TV."
                }
            } else {
                "Set up this device on your Hub."
            },
        );
        if let Some(e) = self.problem {
            body = body.child(ui::subtitle(e).text_color(theme::error()))
        }
        if !matches!(self.stage, Stage::Edit)
            && let Some(t) = &self.target
        {
            body = body.child(row_title(t.address()))
        }
        body = match self.stage {
            Stage::Loading => body.child(ui::subtitle("Checking existing devices…")),
            Stage::Working => body.child(ui::subtitle(
                "Waiting for the device. Accept any pairing request on its screen.",
            )),
            Stage::Saving => body.child(ui::subtitle("Saving and checking the device…")),
            Stage::Edit => self.view_edit(body, cx),
            Stage::Pin => {
                body.child(
                    card()
                        .child(row_title("Enter the code on your device"))
                        .child(self.code.clone())
                        .child(ui::button("submit-pin", "Pair", Tone::Filled).on_click(
                            cx.listener(|this, _: &ClickEvent, w, cx| {
                                w.dismiss_virtual_keyboard();
                                this.pair_device(cx)
                            }),
                        )),
                )
            }
            Stage::Ready => {
                if let (Some(inv), Some(t)) = (&self.inventory, &self.target) {
                    match inv.choices(t) {
                        Err(e) => body = body.child(ui::subtitle(e)),
                        Ok(choices) => {
                            for (i, choice) in choices.into_iter().enumerate() {
                                let (label, detail) = match &choice {
                                    Choice::New => (
                                        "Add as a separate Apple TV",
                                        "Leave infrared devices unchanged.".to_string(),
                                    ),
                                    Choice::Combine(id) => (
                                        "Combine devices",
                                        format!(
                                            "{} · ID {id} • Keep its name, activities and learned buttons.",
                                            inv.name(id)
                                        ),
                                    ),
                                    Choice::Use(id) => (
                                        "Keep this Apple TV",
                                        format!(
                                            "{} · ID {id} • Use the existing device.",
                                            inv.name(id)
                                        ),
                                    ),
                                    Choice::Finish(id) => (
                                        "Hide network copy",
                                        format!(
                                            "{} · ID {id} • Verify the combined device and finish the interrupted save.",
                                            inv.name(id)
                                        ),
                                    ),
                                };
                                let mut option = card().child(ui::subtitle(detail));
                                if choice == Choice::New {
                                    option = option.child(self.name.clone())
                                }
                                body = body.child(option.child(save_button(
                                    i,
                                    label,
                                    Some(choice),
                                    cx,
                                )));
                            }
                        }
                    }
                } else {
                    body =
                        body.child(self.name.clone())
                            .child(save_button(0, "Add device", None, cx))
                }
                body
            }
            Stage::Refresh => body,
        };
        if matches!(self.stage, Stage::Ready | Stage::Pin | Stage::Refresh) {
            let i = self.index;
            body = body.child(
                ui::button("start-over", "Refresh and start again", Tone::Tonal).on_click(
                    cx.listener(move |this, _: &ClickEvent, _, cx| this.start_device(i, cx)),
                ),
            );
        }
        body
    }
}

fn save_button(
    index: usize,
    label: &'static str,
    choice: Option<Choice>,
    cx: &mut Context<HngApp>,
) -> impl IntoElement {
    ui::button(("save-plugin", index), label, Tone::Filled).on_click(cx.listener(
        move |this, _: &ClickEvent, w, cx| {
            w.dismiss_virtual_keyboard();
            if let Err(e) = this.save_plugin_device(choice.clone(), cx)
                && let Some(f) = &mut this.plugins.form
            {
                f.problem = Some(e);
                cx.notify()
            }
        },
    ))
}

impl HngApp {
    pub(super) fn start_device(&mut self, i: usize, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let p = &mut self.plugins;
        let Some(entry) = p
            .entries
            .get(i)
            .filter(|e| e.device_setup().is_some())
            .cloned()
        else {
            return;
        };
        if p.busy.is_some() {
            return;
        }
        p.removing = None;
        let mut f = Form::new(i, entry, cx);
        if f.entry.id() == "apple-tv" {
            f.stage = Stage::Loading;
            p.work = Some(cx.spawn(async move |this, cx| {
                let result = cx
                    .background_spawn(async move { plugins::inventory(&hub) })
                    .await;
                this.update(cx, |this, cx| {
                    if let Some(f) = &mut this.plugins.form {
                        f.loaded(result);
                        cx.notify()
                    }
                })
                .ok();
            }));
        }
        p.form = Some(f);
        cx.notify();
    }

    fn pair_device(&mut self, cx: &mut Context<Self>) {
        let Some(hub) = self.hub.clone() else { return };
        let Some(f) = &mut self.plugins.form else {
            return;
        };
        if !matches!(f.stage, Stage::Edit | Stage::Pin) {
            return;
        }
        let (call, submitted) = match f.challenge(cx) {
            Ok(v) => v,
            Err(e) => {
                f.problem = Some(e);
                cx.notify();
                return;
            }
        };
        f.problem = None;
        f.stage = Stage::Working;
        let entry = f.entry.clone();
        self.plugins.work = Some(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(
                    async move { plugins::pair_device(&hub, &entry, call, submitted) },
                )
                .await;
            this.update(cx, |this, cx| {
                let Some(f) = &mut this.plugins.form else {
                    return;
                };
                match result {
                    Ok(Next::EnterCode) => f.stage = Stage::Pin,
                    Ok(Next::Done(config)) => {
                        f.config.extend(config);
                        f.stage = Stage::Ready
                    }
                    _ => {
                        f.problem = Some(result.err().unwrap_or("Request a new code."));
                        f.stage = Stage::Refresh
                    }
                }
                cx.notify();
            })
            .ok();
        }));
        cx.notify();
    }

    fn save_plugin_device(
        &mut self,
        choice: Option<Choice>,
        cx: &mut Context<Self>,
    ) -> Checked<()> {
        let hub = self.hub.clone().ok_or("Connect to the Hub.")?;
        let f = self.plugins.form.as_mut().ok_or("Choose a device.")?;
        if matches!(f.stage, Stage::Edit) && f.inventory.is_none() {
            f.prepare(cx, false)?;
        } else if !matches!(f.stage, Stage::Ready) {
            return Err("Pair the device first.");
        }
        let entry = f.entry.clone();
        let (plugin, def) = entry.device_setup().ok_or("Check the plugin.")?;
        if pair::must_pair(plugin.pairing()) && !matches!(f.stage, Stage::Ready) {
            return Err("Pair the device first.");
        }
        let name = f.name.read(cx).text();
        if name.trim().is_empty() && matches!(choice, None | Some(Choice::New)) {
            return Err("Enter a device name.");
        }
        let apple = if entry.id() == "apple-tv" {
            let inv = f.inventory.clone().ok_or("Refresh devices.")?;
            let plan = inv.plan(
                f.target.as_ref().ok_or("Choose an Apple TV.")?,
                &choice.ok_or("Choose a device.")?,
                def,
                name.trim(),
                &f.config,
            )?;
            Some((inv, plan))
        } else {
            if pair::required(def, plugin.pairing())
                .iter()
                .any(|field| !f.config.contains_key(&field.key))
            {
                return Err("Complete the required settings first.");
            }
            None
        };
        let call = apple
            .is_none()
            .then(|| pair::save_device(entry.id(), def, &name, &f.config));
        f.stage = Stage::Saving;
        f.problem = None;
        self.plugins.busy = Some(Busy::Saving);
        self.plugins.work = Some(cx.spawn(async move |this, cx| {
            let result = cx
                .background_spawn(async move {
                    if let Some((inv, plan)) = apple {
                        plugins::save_apple(&hub, &entry, inv, plan)
                    } else {
                        plugins::save_device(&hub, &entry, call.unwrap())
                    }
                })
                .await;
            this.update(cx, |this, cx| {
                this.plugins.busy = None;
                match result {
                    Ok(_) => {
                        this.plugins.form = None;
                        this.plugins.notice = Some("Device saved. Open Devices to use it.".into())
                    }
                    Err(e) => {
                        if let Some(f) = &mut this.plugins.form {
                            f.stage = Stage::Refresh;
                            f.problem = Some(e)
                        }
                    }
                }
                cx.notify();
            })
            .ok();
        }));
        cx.notify();
        Ok(())
    }
}

#[test]
fn apple_pin_is_exactly_four_ascii_digits() {
    assert!(valid_pin("apple-tv", "0042"));
    for bad in ["42", "00 42", "00123", "a042", "１２３４"] {
        assert!(!valid_pin("apple-tv", bad))
    }
}
