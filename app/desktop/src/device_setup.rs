//! A device a plugin controls, set up with no web UI (`hng_core::hub::plugins::pair`): its
//! settings, its pairing (a code the device shows, an accept on the device, or the Hub
//! listening), then the Hub device. Opened after installing a plugin that defines a device, and
//! from its row in the library.

use hng_core::hub::plugins::pair::{self, Answer, ConfigField, DeviceDefinition, Next, PairSpec};
use hng_core::hub::plugins::text::Message;
use hng_core::hub::plugins::{self, PluginError, Session};
use serde_json::{Map, Value};

use super::*;
use crate::flows::{FINISHED, WORK};
use crate::install::Stop;
use crate::plugins::{row_button, sim, stop, stop_for};

use pair::apple_tv::{self, Choice, Inventory, Plan};
use std::sync::Arc;

fn load_apple_devices(backend: Backend, session: &Session) -> Result<Inventory, Stop> {
    if backend == Backend::Simulated {
        return apple_tv::read(200,br#"{"devices":[
            {"id":"3","type":"IR","manufacturer":"Apple","name":"Living Room Apple TV","model":"Apple TV 4K",
                "commands":[{"name":"Play","keyCode":"IR:play"}]},
            {"id":"8","type":"plugin:apple-tv","name":"Apple TV (network)","plugin":"apple-tv",
                "config":{"host":"192.0.2.43","port":0}}
        ]}"#).map_err(|_|Stop::new("Preview unavailable","Check the simulated Apple TV list."));
    }
    plugins::request(session, apple_tv::devices(), apple_tv::read)
        .map_err(|e| stop_for(&e, text::Doing::Answer))
}

fn apple_problem(detail: &str) -> Stop {
    Stop::new("Check your Apple TV devices", detail)
}

// A private plugin can have the same id. Recheck before sending a PIN or
// writing a device, even if the library was opened before a plugin change.
fn check_apple_plugin(
    session: &Session,
    expected: Option<&plugins::Installed>,
) -> Result<(), Stop> {
    let hub = plugins::on_hub(session).map_err(|e| stop_for(&e, text::Doing::ListPlugins))?;
    if expected.is_none()
        || !hub.active("apple-tv")
        || !crate::plugins::unchanged(&hub, "apple-tv", expected)
    {
        return Err(apple_problem(
            "The Apple TV plugin changed or stopped. Reopen Plugins before continuing.",
        ));
    }
    Ok(())
}

fn save_apple(
    session: &Session,
    before: Inventory,
    plan: Plan,
    expected: Option<&plugins::Installed>,
) -> Result<String, Stop> {
    check_apple_plugin(session, expected)?;
    let load = || load_apple_devices(Backend::Usb, session);
    let write = |call| {
        check_apple_plugin(session, expected)?;
        plugins::request(session, call, pair::read_saved)
            .map_err(|e| stop_for(&e, text::Doing::Answer))
    };
    plan.execute(&before, load, write, apple_problem)
}

impl DeviceSetup {
    fn apple_choices(&self) -> Result<Vec<Choice>, &'static str> {
        let devices = self
            .apple_devices
            .as_ref()
            .ok_or("Refresh the list before saving.")?;
        let target = self
            .apple_target
            .as_ref()
            .ok_or("Select an Apple TV first.")?;
        if self.saved_connection && !devices.saved().any(|(_, t)| &t == target) {
            return Err("This saved connection changed. Choose it again or pair the Apple TV.");
        }
        devices.choices(target)
    }

    fn apple_choice(&self) -> Option<Choice> {
        if self.pairing != PairState::Paired {
            return None;
        }
        let choices = self.apple_choices().ok()?;
        if choices.len() == 1 && !matches!(choices[0], Choice::Finish(_)) {
            return choices.into_iter().next();
        }
        self.apple_selected.clone().filter(|c| choices.contains(c))
    }
}

/// How the pairing stands.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PairState {
    Idle,
    Starting,
    EnterCode,
    SendingCode,
    /// A `confirm` or `listen` pairing, checked every second.
    Waiting,
    Paired,
    Failed(Message),
}

pub struct DeviceSetup {
    pub id: String,
    pub definition: DeviceDefinition,
    pub spec: Option<PairSpec>,
    pub name: Entity<TextField>,
    pub fields: Vec<(ConfigField, Entity<TextField>)>,
    pub code: Entity<TextField>,
    pub(super) apple_target: Option<pair::AppleTvTarget>,
    apple_install: Option<Arc<plugins::Installed>>,
    apple_devices: Option<Inventory>,
    apple_selected: Option<Choice>,
    saved_connection: bool,
    loading: bool,
    /// The settings that are not essential, shown.
    pub more: bool,
    pub pairing: PairState,
    pub saving: bool,
    pub problem: Option<Stop>,
    /// The name it was added with.
    pub added: Option<String>,
}

impl DeviceSetup {
    fn text_of(&self, key: &str, cx: &App) -> String {
        self.fields
            .iter()
            .find(|(f, _)| f.key == key)
            .map(|(_, e)| e.read(cx).text().trim().to_owned())
            .unwrap_or_default()
    }

    fn host(&self, cx: &App) -> String {
        self.definition
            .host_field()
            .map(|f| self.text_of(&f.key, cx))
            .unwrap_or_default()
    }

    pub(super) fn apple_target(&self, cx: &App) -> Result<pair::AppleTvTarget, &'static str> {
        pair::AppleTvTarget::parse(&self.host(cx), &self.text_of("port", cx))
    }

    fn busy(&self) -> bool {
        self.loading
            || self.saving
            || matches!(
                self.pairing,
                PairState::Starting | PairState::SendingCode | PairState::Waiting
            )
    }
}

/// One pairing call, on the simulated Hub or the real one.
fn pair_call(
    backend: Backend,
    session: &Session,
    id: &str,
    call: hng_core::hub::plugins::api::Call,
    expected: Option<&plugins::Installed>,
) -> Result<Answer, Stop> {
    if backend == Backend::Simulated {
        std::thread::sleep(Duration::from_millis(500));
        return Ok(sim::pair(id, call.body.as_deref().unwrap_or("")));
    }
    if id == "apple-tv" {
        check_apple_plugin(session, expected)?;
    }
    plugins::request(session, call, pair::read).map_err(|e| match e {
        PluginError::Hub(hng_core::hub::plugins::Problem::Refused { message, .. }) => {
            stop(text::pair_failed(Some(&message)))
        }
        other => stop_for(&other, text::Doing::Answer),
    })
}

impl Setup {
    /// Opens the setup of a device of the installed plugin `id`.
    pub fn open_device(&mut self, id: &str, cx: &mut Context<Self>) {
        let p = &mut self.plugins;
        let Some((installed, definition)) = p
            .entries
            .iter()
            .find(|entry| entry.id() == id)
            .and_then(plugins::Entry::device_setup)
        else {
            return;
        };
        let apple_install = (id == "apple-tv").then(|| Arc::new(installed.clone()));
        let definition = definition.clone();
        let spec = installed.pairing().cloned();
        let display = if definition.display_name.is_empty() {
            installed.name.clone()
        } else {
            definition.display_name.clone()
        };
        let name = cx.new(|cx| {
            let mut f = TextField::new(text::DEVICE_NAME, text::DEVICE_NAME_HINT, cx);
            f.set_text(&display, cx);
            f
        });
        let fields: Vec<_> = definition
            .config_fields
            .iter()
            .map(|field| {
                let hint = field.placeholder.clone().unwrap_or_default();
                let entity = cx.new(|cx| {
                    let f = TextField::new(field.label.clone(), hint, cx);
                    if field.secret() {
                        f.password()
                    } else {
                        f
                    }
                });
                (field.clone(), entity)
            })
            .collect();
        let code = cx.new(|cx| TextField::new(text::CODE, "", cx));
        if id == "apple-tv"
            && self.backend == Backend::Simulated
            && std::env::var("HNG_DEMO").as_deref() == Ok("plugins-fork")
        {
            for (field, input) in &fields {
                if field.key == "host" {
                    input.update(cx, |f, cx| f.set_text("192.0.2.42", cx));
                }
            }
            code.update(cx, |f, cx| f.set_text("0420", cx));
        }
        p.close_matter();
        p.device = Some(DeviceSetup {
            id: id.to_owned(),
            definition,
            spec,
            name,
            fields,
            code,
            apple_target: None,
            apple_install,
            apple_devices: None,
            apple_selected: None,
            saved_connection: false,
            loading: false,
            more: false,
            pairing: PairState::Idle,
            saving: false,
            problem: None,
            added: None,
        });
        self.step = FINISHED;
        if id == "apple-tv" {
            self.refresh_apple_devices(cx);
        }
        cx.notify();
    }

    fn refresh_apple_devices(&mut self, cx: &mut Context<Self>) {
        let Some(session) = self.plugins.session.clone() else {
            return;
        };
        let Some(d) = self.plugins.device.as_mut() else {
            return;
        };
        if d.busy() || d.id != "apple-tv" {
            return;
        }
        d.loading = true;
        d.apple_selected = None;
        d.apple_devices = None;
        d.problem = None;
        let backend = self.backend;
        let field = d.code.clone();
        self._work = vec![cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move { load_apple_devices(backend, &session) })
                .await;
            this.update(cx, |this, cx| {
                if let Some(d) = this.plugins.device.as_mut().filter(|d| d.code == field) {
                    d.loading = false;
                    match result {
                        Ok(inventory) => d.apple_devices = Some(inventory),
                        Err(e) => d.problem = Some(e),
                    }
                    cx.notify();
                }
            })
            .ok();
        })];
        cx.notify();
    }

    fn use_apple_connection(&mut self, target: &pair::AppleTvTarget, cx: &mut Context<Self>) {
        let Some(d) = self.plugins.device.as_mut() else {
            return;
        };
        if d.busy() || d.id != "apple-tv" {
            return;
        }
        for (f, entity) in &d.fields {
            let value = match f.key.as_str() {
                "host" => target.host().to_owned(),
                "port" => target.port().to_string(),
                _ => continue,
            };
            entity.update(cx, |f, cx| f.set_text(&value, cx));
        }
        d.apple_target = Some(target.clone());
        d.saved_connection = true;
        d.apple_selected = None;
        d.pairing = PairState::Paired;
        d.problem = None;
        cx.notify();
    }

    pub fn close_device(&mut self) {
        self.plugins.device = None;
    }

    /// Starts the pairing; a `confirm` or `listen` one is then checked every second.
    fn device_pair(&mut self, cx: &mut Context<Self>) {
        let Some(session) = self.plugins.session.clone() else {
            return;
        };
        let Some(d) = &mut self.plugins.device else {
            return;
        };
        let Some(spec) = d.spec.clone() else {
            return;
        };
        if d.busy() {
            return;
        }
        let host = d.host(cx);
        if spec.needs_host() && host.is_empty() {
            let label = d.definition.host_field().map(|f| f.label.clone());
            d.problem = Some(stop(text::device_missing(
                label.as_deref().unwrap_or("Hostname / IP Address"),
            )));
            cx.notify();
            return;
        }
        d.problem = None;
        let call = if d.id == "apple-tv" {
            let target = match d.apple_target(cx) {
                Ok(target) => target,
                Err(message) => {
                    d.problem = Some(Stop::new("Check the Apple TV address and port", message));
                    cx.notify();
                    return;
                }
            };
            let call = target.request(&spec, None);
            d.apple_target = Some(target);
            d.apple_selected = None;
            d.saved_connection = false;
            call
        } else {
            pair::start(&d.id, &spec, &host)
        };
        d.pairing = PairState::Starting;
        let id = d.id.clone();
        let expected = d.apple_install.clone();
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let first = {
                let (session, id, expected) = (session.clone(), id.clone(), expected.clone());
                cx.background_executor()
                    .spawn(
                        async move { pair_call(backend, &session, &id, call, expected.as_deref()) },
                    )
                    .await
            };
            let answered_wait;
            let mut next = match first {
                Ok(answer) => {
                    answered_wait = answer.timeout_s;
                    pair::next(spec.kind, &answer, false)
                }
                Err(stop) => {
                    this.update(cx, |this, cx| fail(this, stop, cx)).ok();
                    return;
                }
            };
            let until = Instant::now() + Duration::from_secs(spec.wait_s(answered_wait) as u64);
            loop {
                let more = this
                    .update(cx, |this, cx| apply(this, &next, cx))
                    .unwrap_or(false);
                if !more {
                    return;
                }
                if Instant::now() > until {
                    this.update(cx, |this, cx| {
                        if let Some(d) = &mut this.plugins.device {
                            d.pairing = PairState::Failed(text::pair_failed(None));
                        }
                        cx.notify();
                    })
                    .ok();
                    return;
                }
                cx.background_executor().timer(Duration::from_secs(1)).await;
                let (session, id2, expected) = (session.clone(), id.clone(), expected.clone());
                let answer = cx
                    .background_executor()
                    .spawn(async move {
                        pair_call(
                            backend,
                            &session,
                            &id2,
                            pair::status(&id2),
                            expected.as_deref(),
                        )
                    })
                    .await;
                next = match answer {
                    Ok(a) => pair::next(spec.kind, &a, false),
                    Err(stop) => {
                        this.update(cx, |this, cx| fail(this, stop, cx)).ok();
                        return;
                    }
                };
            }
        });
        self._work = vec![task];
        cx.notify();
    }

    /// Sends the code the device shows.
    fn device_send_code(&mut self, cx: &mut Context<Self>) {
        let Some(session) = self.plugins.session.clone() else {
            return;
        };
        let Some(d) = &mut self.plugins.device else {
            return;
        };
        let Some(spec) = d.spec.clone() else {
            return;
        };
        let code = d.code.read(cx).text().trim().to_owned();
        if code.is_empty() || d.busy() {
            return;
        }
        if d.id == "apple-tv" && (code.len() != 4 || !code.bytes().all(|c| c.is_ascii_digit())) {
            d.problem = Some(Stop::new(
                "Check the code",
                "Enter the four digits shown on your Apple TV.",
            ));
            cx.notify();
            return;
        }
        if d.id == "apple-tv"
            && !d
                .apple_target(cx)
                .is_ok_and(|t| d.apple_target.as_ref() == Some(&t))
        {
            d.pairing = PairState::Idle;
            d.code.update(cx, |f, cx| f.set_text("", cx));
            d.problem = Some(Stop::new(
                "The address or port changed",
                "Pair again with this Apple TV.",
            ));
            cx.notify();
            return;
        }
        d.code.update(cx, |f, cx| f.set_text("", cx));
        d.problem = None;
        d.pairing = PairState::SendingCode;
        let id = d.id.clone();
        let expected = d.apple_install.clone();
        let call = match &d.apple_target {
            Some(target) => target.request(&spec, Some(&code)),
            None => pair::pin(&id, &spec, &d.host(cx), &code),
        };
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let answer = cx
                .background_executor()
                .spawn(async move { pair_call(backend, &session, &id, call, expected.as_deref()) })
                .await;
            this.update(cx, |this, cx| match answer {
                Ok(a) => {
                    apply(this, &pair::next(spec.kind, &a, true), cx);
                }
                Err(stop) => fail(this, stop, cx),
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// Adds the device to the Hub, once what it needs is filled (and it is paired, when its
    /// pairing makes its keys).
    fn device_add(&mut self, cx: &mut Context<Self>) {
        let Some(session) = self.plugins.session.clone() else {
            return;
        };
        let Some(d) = &mut self.plugins.device else {
            return;
        };
        if d.busy() {
            return;
        }
        if let Some(missing) = pair::required(&d.definition, d.spec.as_ref())
            .into_iter()
            .find(|f| d.text_of(&f.key, cx).is_empty())
        {
            d.problem = Some(stop(text::device_missing(&missing.label)));
            cx.notify();
            return;
        }
        if d.id == "apple-tv"
            && d.pairing == PairState::Paired
            && !d
                .apple_target(cx)
                .is_ok_and(|t| d.apple_target.as_ref() == Some(&t))
        {
            d.pairing = PairState::Idle;
            d.problem = Some(Stop::new(
                "The address or port changed",
                "Pair again with this Apple TV before adding it.",
            ));
            cx.notify();
            return;
        }
        if pair::must_pair(d.spec.as_ref()) && d.pairing != PairState::Paired {
            let spec = d.spec.clone().unwrap_or_else(|| unreachable!());
            d.problem = Some(stop(Message::new(
                text::pair_button(&spec),
                spec.instructions.clone().unwrap_or_default(),
            )));
            cx.notify();
            return;
        }
        let typed: Vec<(String, String)> = d
            .fields
            .iter()
            .map(|(f, e)| (f.key.clone(), e.read(cx).text().to_owned()))
            .collect();
        let config = d.definition.config(&typed);
        let mut name = d.name.read(cx).text().trim().to_owned();
        if name.is_empty() {
            name = d.definition.display_name.clone();
        }
        let expected = d.apple_install.clone();
        enum Save {
            Apple(Inventory, Plan),
            Other(plugins::api::Call),
        }
        let save = if d.id == "apple-tv" {
            let (Some(inventory), Some(target), Some(choice)) =
                (&d.apple_devices, &d.apple_target, d.apple_choice())
            else {
                return;
            };
            match inventory.plan(target, &choice, &d.definition, &name, &config) {
                Ok(plan) => {
                    name = plan.name.clone();
                    Save::Apple(inventory.clone(), plan)
                }
                Err(message) => {
                    d.problem = Some(apple_problem(message));
                    cx.notify();
                    return;
                }
            }
        } else {
            Save::Other(pair::save_device(&d.id, &d.definition, &name, &config))
        };
        let field = d.code.clone();
        d.problem = None;
        d.saving = true;
        let backend = self.backend;
        let task = cx.spawn(async move |this, cx| {
            let result = cx
                .background_executor()
                .spawn(async move {
                    if backend == Backend::Simulated {
                        std::thread::sleep(Duration::from_millis(600));
                        return Ok("12".to_owned());
                    }
                    match save {
                        Save::Apple(inventory, plan) => {
                            save_apple(&session, inventory, plan, expected.as_deref())
                        }
                        Save::Other(call) => plugins::request(&session, call, pair::read_saved)
                            .map_err(|e| stop_for(&e, text::Doing::Answer)),
                    }
                })
                .await;
            this.update(cx, |this, cx| {
                if let Some(d) = this.plugins.device.as_mut().filter(|d| d.code == field) {
                    d.saving = false;
                    match result {
                        Ok(_) => d.added = Some(name),
                        Err(stop) => d.problem = Some(stop),
                    }
                }
                cx.notify();
            })
            .ok();
        });
        self._work = vec![task];
        cx.notify();
    }

    /// The device setup.
    pub fn device_view(&self, d: &DeviceSetup, cx: &mut Context<Self>) -> AnyElement {
        let busy = d.busy();
        let mut content = div().flex().flex_col().gap_3();
        let apple = d.id == "apple-tv";
        let code_step = apple
            && matches!(
                d.pairing,
                PairState::Starting
                    | PairState::EnterCode
                    | PairState::SendingCode
                    | PairState::Paired
            );
        if let Some(name) = &d.added {
            let added = match d.apple_choice(){
                Some(Choice::Combine(_)|Choice::Finish(_))=>Message::new(
                    format!("{name} is now one device"),
                    "Your activities and button assignments are still linked to the original device."),
                Some(Choice::Use(_))=>Message::new(format!("{name} is on the Hub"),"Your existing device was kept."),
                _=>text::device_added(name)
            };
            content = content.child(notice_card(theme::live(), added.title, added.detail));
        } else if code_step {
            content = content.child(details_card(vec![
                (
                    "Device",
                    d.apple_choice()
                        .and_then(|choice| match choice {
                            Choice::Combine(id) | Choice::Use(id) | Choice::Finish(id) => {
                                Some(d.apple_devices.as_ref()?.name(&id).to_owned())
                            }
                            Choice::New => None,
                        })
                        .unwrap_or_else(|| d.name.read(cx).text().trim().to_owned()),
                ),
                (
                    "Apple TV address",
                    d.apple_target
                        .as_ref()
                        .map(|t| t.address())
                        .unwrap_or_default(),
                ),
            ]));
            if let Some(spec) = d.spec.as_ref().filter(|_| !d.saved_connection) {
                content = content.child(pairing_section(d, spec, cx));
            }
            if !busy {
                content = content.child(link_button(
                    "apple-edit",
                    if d.saved_connection {
                        "Choose another Apple TV"
                    } else {
                        "Change device details"
                    },
                    cx,
                    |this, cx| {
                        if let Some(d) = &mut this.plugins.device {
                            d.pairing = PairState::Idle;
                            d.saved_connection = false;
                            d.apple_selected = None;
                            d.apple_target = None;
                            d.code.update(cx, |f, cx| f.set_text("", cx));
                            d.problem = None;
                            cx.notify();
                        }
                    },
                ));
            }
        } else {
            if let Some(help) =
                text::device_help(&d.id).filter(|_| !apple && d.pairing == PairState::Idle)
            {
                content = content.child(
                    div()
                        .p(px(16.0))
                        .rounded(px(theme::RADIUS_SMALL_CARD))
                        .bg(theme::key())
                        .text_size(px(13.0))
                        .line_height(px(20.0))
                        .child(help),
                );
            }
            content = content
                .child(field_label(text::DEVICE_NAME))
                .child(d.name.clone());
            let spec = d.spec.as_ref();
            let (shown, hidden): (Vec<_>, Vec<_>) =
                d.fields.iter().partition(|(f, _)| f.essential(spec));
            for (field, entity) in &shown {
                content = content
                    .child(dynamic_label(field.label.clone()))
                    .child(entity.clone());
            }
            if !hidden.is_empty() {
                content = content.child(link_button(
                    "device-more",
                    if d.more {
                        text::FEWER_SETTINGS
                    } else {
                        text::MORE_SETTINGS
                    },
                    cx,
                    |this, cx| {
                        if let Some(d) = &mut this.plugins.device {
                            d.more = !d.more;
                        }
                        cx.notify();
                    },
                ));
                if d.more {
                    for (field, entity) in &hidden {
                        content = content
                            .child(dynamic_label(field.label.clone()))
                            .child(entity.clone());
                    }
                }
            }
            if let Some(spec) = spec {
                content = content.child(pairing_section(d, spec, cx));
            }
        }
        if apple && d.added.is_none() && (d.pairing == PairState::Paired || !code_step) {
            content = content.child(apple_options(d, cx));
        }
        if let Some(stop) = &d.problem {
            content = content.child(problem_card(stop.title.clone(), stop.detail.clone()));
        }
        if d.saving {
            content = content.child(status_chip(
                theme::primary(),
                if apple {
                    "Checking your Apple TV"
                } else {
                    text::ADDING_DEVICE
                },
                true,
            ));
        }
        let heading = if apple && d.added.is_some() {
            Message::new(
                "Apple TV is ready",
                "Sync your remote to refresh its device list.",
            )
        } else if d.added.is_some() {
            Message::new("Device added", "Your device is ready to use in activities.")
        } else if apple && d.pairing == PairState::Paired {
            Message::new(
                if d.saved_connection {
                    "Use a saved Apple TV"
                } else {
                    "Apple TV paired"
                },
                "Choose how this Apple TV should appear on your remote.",
            )
        } else if code_step {
            Message::new("Enter the Apple TV code", "Use the four digits on your TV.")
        } else if apple {
            Message::new(
                "Set up Apple TV",
                "Use a saved connection below or wake your Apple TV and enter its address from Settings › Network. Setup finds the port automatically.",
            )
        } else {
            text::device_heading(&d.definition.display_name)
        };
        let more_plugins = secondary_button(
            "device-more-plugins",
            text::MORE_PLUGINS,
            cx,
            |this, _, cx| {
                this.close_device();
                this.step = WORK;
                cx.notify();
            },
        );
        let forward = if d.added.is_some() {
            primary_button(
                "device-another",
                text::ANOTHER_DEVICE,
                true,
                cx,
                |this, _, cx| {
                    if let Some(id) = this.plugins.device.as_ref().map(|d| d.id.clone()) {
                        this.open_device(&id, cx);
                    }
                },
            )
            .into_any_element()
        } else {
            primary_button(
                "device-add",
                match d.apple_choice() {
                    Some(Choice::Combine(_)) => "Combine devices",
                    Some(Choice::Finish(_)) => "Hide network copy",
                    Some(Choice::Use(_)) => "Use existing device",
                    _ => text::ADD_DEVICE,
                },
                !busy
                    && (!apple || d.apple_choice().is_some())
                    && (!pair::must_pair(d.spec.as_ref()) || d.pairing == PairState::Paired),
                cx,
                |this, _, cx| this.device_add(cx),
            )
            .into_any_element()
        };
        step_layout(
            self.narrow,
            hub_illustration(if busy {
                HubLook::Working
            } else if d.added.is_some() {
                HubLook::Live
            } else {
                HubLook::Idle
            }),
            heading.title,
            heading.detail,
            content,
            footer(Some(more_plugins.into_any_element()), forward),
        )
        .into_any_element()
    }
}

/// What an answer leads to; `true` while the pairing should be checked again.
fn apply(this: &mut Setup, next: &Next, cx: &mut Context<Setup>) -> bool {
    let Some(d) = &mut this.plugins.device else {
        return false;
    };
    let more = match next {
        Next::EnterCode => {
            d.pairing = PairState::EnterCode;
            false
        }
        Next::Wait => {
            d.pairing = PairState::Waiting;
            true
        }
        Next::Done(config) => {
            fill(d, config, cx);
            d.pairing = PairState::Paired;
            false
        }
        Next::Failed(said) => {
            d.pairing = PairState::Failed(text::pair_failed(said.as_deref()));
            false
        }
    };
    cx.notify();
    more
}

fn fail(this: &mut Setup, stop: Stop, cx: &mut Context<Setup>) {
    if let Some(d) = &mut this.plugins.device {
        d.pairing = PairState::Failed(Message::new(stop.title, stop.detail));
    }
    cx.notify();
}

/// The settings a pairing returned go into their fields, where the user sees them.
fn fill(d: &DeviceSetup, config: &Map<String, Value>, cx: &mut Context<Setup>) {
    for (key, value) in config {
        if let Some((_, entity)) = d.fields.iter().find(|(f, _)| f.key == *key) {
            let text = match value {
                Value::String(s) => s.clone(),
                other => other.to_string(),
            };
            entity.update(cx, |f, cx| f.set_text(&text, cx));
        }
    }
}

/// The pairing: its button, the code field, how it stands.
fn pairing_section(d: &DeviceSetup, spec: &PairSpec, cx: &mut Context<Setup>) -> impl IntoElement {
    let mut section = div()
        .flex()
        .flex_col()
        .gap_3()
        .p(px(16.0))
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::key());
    if let Some(title) = spec.title.as_ref().filter(|_| d.id != "apple-tv") {
        section = section.child(div().font_weight(FontWeight::MEDIUM).child(title.clone()));
    }
    if let Some(about) = spec
        .description
        .clone()
        .or_else(|| spec.instructions.clone())
        .filter(|_| d.id != "apple-tv")
    {
        section = section.child(
            div()
                .text_size(px(13.0))
                .line_height(px(20.0))
                .text_color(theme::text_variant())
                .child(about),
        );
    }
    match &d.pairing {
        PairState::Starting | PairState::SendingCode => {
            section = section.child(status_chip(theme::primary(), text::PAIRING, true));
        }
        PairState::Waiting => {
            let wait = text::pairing_wait(spec);
            section = section.child(status_chip(theme::primary(), &wait.title, true));
            if !wait.detail.is_empty() && spec.description.is_some() {
                section = section.child(div().text_size(px(13.0)).child(wait.detail));
            }
        }
        PairState::EnterCode => {
            section = section
                .child(dynamic_label(text::code_prompt(spec)))
                .child(d.code.clone())
                .child(div().flex().child(row_button(
                    ("device-send-code", 0),
                    text::SEND_CODE,
                    true,
                    true,
                    cx,
                    |this, cx| this.device_send_code(cx),
                )));
        }
        PairState::Paired => {
            let paired = text::paired(spec.kind);
            section = section.child(status_chip(theme::live(), &paired.title, false));
        }
        PairState::Idle | PairState::Failed(_) => {}
    }
    if let PairState::Failed(message) = &d.pairing {
        section = section.child(problem_card(message.title.clone(), message.detail.clone()));
    }
    if matches!(
        d.pairing,
        PairState::Idle | PairState::Failed(_) | PairState::Paired
    ) && !(d.id == "apple-tv" && d.pairing == PairState::Paired)
    {
        let again = d.pairing != PairState::Idle;
        section = section.child(div().flex().child(row_button(
            ("device-pair", usize::from(again)),
            text::pair_button(spec),
            d.pairing == PairState::Idle || matches!(d.pairing, PairState::Failed(_)),
            !d.saving,
            cx,
            |this, cx| this.device_pair(cx),
        )));
    }
    section
}

fn apple_options(d: &DeviceSetup, cx: &mut Context<Setup>) -> impl IntoElement {
    let mut card = div()
        .flex()
        .flex_col()
        .gap_2()
        .p(px(16.))
        .bg(theme::key())
        .rounded(px(theme::RADIUS_SMALL_CARD));
    if d.loading {
        return card.child(status_chip(
            theme::primary(),
            "Checking saved devices",
            true,
        ));
    }
    if let Some(inventory) = &d.apple_devices {
        if d.pairing == PairState::Paired {
            match d.apple_choices() {
                Ok(choices) => {
                    let selected = d.apple_choice();
                    let network = choices.iter().any(|v| matches!(v, Choice::Use(_)));
                    for (i, choice) in choices.into_iter().enumerate() {
                        let label = match &choice {
                            Choice::Combine(id) => {
                                format!("Combine with {} · #{}", inventory.name(id), id)
                            }
                            Choice::Use(id) => format!("Use {} · #{}", inventory.name(id), id),
                            Choice::Finish(id) => format!(
                                "Keep {} · #{} and hide the network copy",
                                inventory.name(id),
                                id
                            ),
                            Choice::New => "Add as a separate Apple TV".to_owned(),
                        };
                        card = card.child(div().flex().child(row_button(
                            ("apple-choice", i),
                            label,
                            selected.as_ref() == Some(&choice),
                            !d.busy(),
                            cx,
                            move |this, cx| {
                                if let Some(d) = this.plugins.device.as_mut() {
                                    d.apple_selected = Some(choice.clone());
                                    d.problem = None;
                                    cx.notify();
                                }
                            },
                        )));
                    }
                    let detail = match selected {
                        Some(Choice::Combine(_)) if network => "Keep the original name and buttons. The network copy will be hidden from the remote. Existing activities can still use it.",
                        Some(Choice::Combine(_)) => "Keep the original name, activities and button assignments. One Apple TV will appear on the remote.",
                        Some(Choice::New) => "Save this Apple TV as a new device on the Hub.",
                        Some(Choice::Use(_)) => "Use the device already saved at this address. No new entry will be added.",
                        Some(Choice::Finish(_)) => "The combined device is already saved. Only the separate network copy will be hidden.",
                        None => "Choose the original Apple TV that matches this address.",
                    };
                    card = card.child(
                        div()
                            .text_size(px(13.))
                            .text_color(theme::text_variant())
                            .child(detail),
                    );
                }
                Err(message) => {
                    card = card.child(problem_card("Check your devices".into(), message.into()))
                }
            }
        } else {
            for (i, (name, target)) in inventory.saved().enumerate() {
                let label = format!("Use saved {} · {}", name, target.address());
                card = card.child(div().flex().child(row_button(
                    ("apple-saved", i),
                    label,
                    false,
                    !d.busy(),
                    cx,
                    move |this, cx| this.use_apple_connection(&target, cx),
                )));
            }
        }
    }
    if !d.busy() {
        card = card.child(link_button(
            "apple-refresh",
            "Refresh devices",
            cx,
            |this, cx| this.refresh_apple_devices(cx),
        ));
    }
    card
}

/// A field's label from the plugin's manifest.
fn dynamic_label(label: String) -> impl IntoElement {
    div()
        .text_size(px(13.0))
        .text_color(theme::text_variant())
        .mb(px(-4.0))
        .child(label)
}

/// A quiet text button ("More settings").
fn link_button(
    id: &'static str,
    label: &'static str,
    cx: &mut Context<Setup>,
    on_press: impl Fn(&mut Setup, &mut Context<Setup>) + 'static,
) -> impl IntoElement {
    div()
        .id(id)
        .role(Role::Button)
        .aria_label(label)
        .focusable()
        .tab_stop(true)
        .self_start()
        .text_size(px(14.0))
        .text_color(theme::primary())
        .cursor_pointer()
        .on_click(cx.listener(move |this, _, _, cx| on_press(this, cx)))
        .child(label)
}
