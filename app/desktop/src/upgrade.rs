//! One verified Hub, followed by optional Matter and remote work.
//! Nested screens keep their own step numbers. The progress bar follows the guide.
use super::*;
use crate::maintain::{HubInfo, Job, Target};
use hng_core::hub::{remotes::Model, system::Mode};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(usize)]
pub enum Stage {
    Matter = 2,
    Remotes = 3,
    Summary = 4,
}

#[derive(Default, Clone, Copy, Debug, PartialEq, Eq)]
pub enum Home {
    #[default]
    Skipped,
    Unconfirmed,
    Installed,
    Paired,
}

impl Home {
    pub fn checked(ready: bool, homes: Option<u32>) -> Self {
        match (ready, homes) {
            (true, Some(1..)) => Self::Paired,
            (true, Some(0)) => Self::Installed,
            _ => Self::Unconfirmed,
        }
    }

    fn label(self) -> &'static str {
        match self {
            Self::Skipped => "Skipped",
            Self::Unconfirmed => "Connection unconfirmed",
            Self::Installed => "Installed · pairing unconfirmed",
            Self::Paired => "Home pairing saved",
        }
    }
}

pub struct Guide {
    pub stage: Stage,
    pub target: Target,
    pub home: Home,
    pub updated: Vec<String>,
    pub heard: bool,
    pub attempted: bool,
}

impl Guide {
    fn new(info: &HubInfo, installed: &install::Installed) -> Option<Self> {
        let version = installed.version.as_deref()?;
        if installed.address != info.address
            || version.strip_prefix('v').unwrap_or(version) != install::preview_version()
        {
            return None;
        }
        Some(Self {
            stage: Stage::Matter,
            target: Target {
                address: info.address.clone(),
                unit: info.unit,
                job: Job::Update,
            },
            home: Home::Skipped,
            updated: vec![],
            heard: false,
            attempted: false,
        })
    }

    fn remote_label(&self) -> String {
        if self.updated.is_empty() {
            return if self.attempted {
                "Update unconfirmed"
            } else {
                "No USB update"
            }
            .into();
        }
        format!(
            "{} · {}",
            self.updated.join(", "),
            install::preview_version()
        )
    }
}

impl InstallStep {
    // Re-checking a Hub after a network timeout must not run the write phases again.
    pub(super) fn retry_check_only(&self) -> bool {
        self.stop.is_some()
            && self.list == maintain::UPDATE
            && self.phases.len() == maintain::UPDATE.len()
            && matches!(self.phases.last(), Some(PhaseState::Failed))
            && self.phases[..self.phases.len() - 1]
                .iter()
                .all(|p| matches!(p, PhaseState::Done(_)))
    }
}

fn item(
    number: &'static str,
    heading: &'static str,
    detail: impl Into<SharedString>,
) -> impl IntoElement {
    div()
        .flex()
        .items_center()
        .gap_3()
        .p_3()
        .rounded(px(theme::RADIUS_SMALL_CARD))
        .bg(theme::card())
        .child(
            div()
                .flex()
                .items_center()
                .justify_center()
                .size(px(32.))
                .flex_none()
                .rounded_full()
                .bg(theme::primary_container())
                .text_color(theme::primary())
                .font_weight(FontWeight::MEDIUM)
                .child(number),
        )
        .child(
            div()
                .flex_1()
                .min_w(px(0.))
                .flex()
                .flex_col()
                .gap_1()
                .child(div().font_weight(FontWeight::MEDIUM).child(heading))
                .child(
                    div()
                        .text_size(px(13.))
                        .line_height(px(18.))
                        .text_color(theme::text_variant())
                        .child(detail.into()),
                ),
        )
}

impl Setup {
    pub(super) fn update_before(
        &self,
        info: &HubInfo,
        back: Option<AnyElement>,
        cx: &mut Context<Self>,
    ) -> AnyElement {
        let version = install::preview_version();
        let current = info.version.as_deref().unwrap_or("Unknown");
        let issue=match info.mode {
            Mode::Stock=>Some("This Hub runs Logitech software. Return to the start screen and choose Set up Hub."),
            Mode::OldLayout=>Some("This Hub uses the older partition layout. This guided upgrade cannot migrate it."),
            Mode::Current=>info.upgrade_issue(self.backend,self.maintain.release.as_deref()),
        };
        let mut body = div().flex().flex_col().gap_2().child(status_chip(
            theme::primary(),
            &format!("{}  ·  {}  →  avias8 {}", info.address, current, version),
            false,
        ));
        if let Some(reason) = issue {
            body = body.child(notice_card(theme::warning(), "Upgrade unavailable", reason));
        } else {
            body = body
                .child(item(
                    "1",
                    "Back up and upgrade",
                    "Save settings on this computer. Keep your devices and activities.",
                ))
                .child(item(
                    "2",
                    "Connect your home",
                    "Add Matter to your home app or keep your existing pairing.",
                ))
                .child(item(
                    "3",
                    "Match your remotes",
                    "Update touchscreens by USB and test your buttons.",
                ));
        }
        step_layout(
            self.narrow,
            hub_illustration(HubLook::Idle),
            "Upgrade to Harmony-NG by avias8",
            "Setup verifies the avias8 files even if the versions match.",
            body,
            div()
                .flex_none()
                .flex()
                .flex_col()
                .gap_1()
                .when(issue.is_none(), |v| {
                    v.child(
                        div().text_color(theme::warning()).text_size(px(13.)).child(
                            "Keep the Hub powered and this computer awake during the restart.",
                        ),
                    )
                })
                .child(footer(
                    back,
                    primary_button(
                        "upgrade-start",
                        "Back up and upgrade",
                        issue.is_none(),
                        cx,
                        |this, _, cx| this.start_job(cx),
                    ),
                )),
        )
        .into_any_element()
    }

    pub(super) fn enter_upgrade(&mut self, cx: &mut Context<Self>) {
        let m = &self.maintain;
        self.upgrade = m
            .info
            .as_ref()
            .zip(m.run.installed.as_ref())
            .filter(|_| m.job == Some(Job::Update) && !m.run.running && m.run.stop.is_none())
            .and_then(|(info, installed)| Guide::new(info, installed));
        if self.upgrade.is_none() {
            self.maintain.run.stop=Some(install::Stop::new("Upgrade couldn’t be verified",
                "Check the selected Hub and the version it reports. Setup has stopped before Matter and remote setup."));
            self.step = flows::WORK;
        } else {
            self.plugins.session = None;
            self.remotes.session = None;
            self.step = flows::FINISHED;
        }
        cx.notify();
    }

    pub(super) fn guide_to(&mut self, stage: Stage, cx: &mut Context<Self>) {
        let Some(g) = &mut self.upgrade else { return };
        g.stage = stage;
        self.leave_form(cx);
        self.plugins.close_matter();
        self.plugins.password.update(cx, |f, cx| f.set_text("", cx));
        self.plugins.confirm.update(cx, |f, cx| f.set_text("", cx));
        self.plugins.after_install = false;
        self.plugins.matter_direct = false;
        self.plugins.resume_devices = false;
        self.remotes.stop();
        self.remotes.after_install = false;
        self.flow = Some(Flow::Update);
        self.step = stage as usize;
        cx.notify();
    }

    fn guide_open_home(&mut self, cx: &mut Context<Self>) {
        let Some(g) = &self.upgrade else { return };
        let address = g.target.address.clone();
        self.plugins_for(&address, true, cx);
    }

    pub(super) fn guide_open_remotes(&mut self, cx: &mut Context<Self>) {
        let Some(g) = &self.upgrade else { return };
        let address = g.target.address.clone();
        self.flow = Some(Flow::Remotes);
        self.step = flows::HUB;
        self.maintain
            .address
            .update(cx, |field, cx| field.set_text(&address, cx));
        self.look_for_remotes(cx);
    }

    /// No editable address while continuing a verified upgrade.
    pub(super) fn upgrade_connect(&self, cx: &mut Context<Self>) -> AnyElement {
        let home = self.flow == Some(Flow::Plugins);
        let (busy, problem) = if home {
            (self.plugins.busy.is_some(), self.plugins.problem.as_ref())
        } else {
            (self.remotes.busy.is_some(), self.remotes.problem.as_ref())
        };
        let Some(g) = &self.upgrade else {
            return div().into_any_element();
        };
        let mut body = div().flex().flex_col().gap_2();
        if let Some(problem) = problem {
            body = body.child(problem_card(problem.title.clone(), problem.detail.clone()));
        }
        let back = (!busy).then(|| {
            secondary_button("upgrade-return", "Back", cx, move |this, _, cx| {
                this.guide_to(if home { Stage::Matter } else { Stage::Remotes }, cx)
            })
            .into_any_element()
        });
        step_layout(
            self.narrow,
            hub_illustration(HubLook::Searching),
            if home {
                "Checking Matter"
            } else {
                "Checking remotes"
            },
            format!("Using your upgraded Hub at {}", g.target.address),
            body,
            footer(
                back,
                primary_button(
                    "upgrade-retry",
                    if busy { "Connecting…" } else { "Try again" },
                    !busy,
                    cx,
                    move |this, _, cx| {
                        if home {
                            this.guide_open_home(cx)
                        } else {
                            this.guide_open_remotes(cx)
                        }
                    },
                ),
            ),
        )
        .into_any_element()
    }

    pub(super) fn upgrade_page(&self, cx: &mut Context<Self>) -> AnyElement {
        let Some(g) = self.upgrade.as_ref() else {
            return div().into_any_element();
        };
        let version = install::preview_version();
        let chip = status_chip(
            theme::live(),
            &format!("avias8 {} verified  ·  {}", version, g.target.address),
            false,
        );
        let body = div().flex().flex_col().gap_3().child(chip);
        match g.stage {
            Stage::Matter=> step_layout(self.narrow,hub_illustration(HubLook::Live),
                "Connect your smart home",
                "Your Hub is backed up and upgraded. Connect to Apple Home or Google Home. Alexa support is experimental.",
                body.child(item("1","Review what you’ll share","Sign in to this Hub and check the activity names before adding them to your home."))
                    .child(item("2","Add your Hub once","Setup checks the bridge and shows a QR code when it’s ready. Existing home pairings can stay in place.")),
                footer(Some(secondary_button("upgrade-skip-home","Skip for now",cx,
                    |this,_,cx|this.guide_to(Stage::Remotes,cx)).into_any_element()),
                    primary_button("upgrade-home","Set up Matter",true,cx,|this,_,cx|this.guide_open_home(cx)))).into_any_element(),
            Stage::Remotes=>{
                let updated=!g.updated.is_empty();
                let back=secondary_button("upgrade-home-back","Back",cx,|this,_,cx|this.guide_to(Stage::Matter,cx));
                step_layout(self.narrow,remote_art::remote_image(Model::Ultimate,330.,|_|false,0.,false),
                    "Match your remote to your Hub",
                    "Choose your remote type. If you have more than one touchscreen, update them one at a time.",
                    body.when(updated,|b|b.child(status_chip(theme::live(),&g.remote_label(),false)))
                        .child(flows::action_row("upgrade-usb","Touchscreen with Harmony-NG",
                            format!("Back up and install avias8 {version} over USB. Use the computer with the remote’s owner key."),cx,
                            |this,_,cx|this.open_handset(cx)))
                        .child(flows::action_row("upgrade-test","Pair or test buttons",
                            "Companion and Smart Control need no software update. Test a button before pairing again.",cx,
                            |this,_,cx|this.guide_open_remotes(cx))),
                    footer(Some(back.into_any_element()),secondary_button("upgrade-summary",if updated {"Review upgrade"}else{"Skip for now"},cx,
                        |this,_,cx|this.guide_to(Stage::Summary,cx)))).into_any_element()
            }
            Stage::Summary=>step_layout(self.narrow,hub_illustration(HubLook::Live),"Your Hub is upgraded",
                "You can return to Matter or Remotes from Manage a Hub at any time.",
                body.child(details_card(vec![
                    ("Hub settings","Backed up on this computer".into()),
                    ("Matter",g.home.label().into()),
                    ("Remote software",g.remote_label()),
                    ("Button test",if g.heard {"Button received"}else{"Not confirmed"}.into())]))
                    .child(div().flex().flex_wrap().gap_2()
                        .child(secondary_button("revisit-home","Matter",cx,|this,_,cx|this.guide_to(Stage::Matter,cx)))
                        .child(secondary_button("revisit-remote","Remotes",cx,|this,_,cx|this.guide_to(Stage::Remotes,cx)))),
                footer(None,primary_button("upgrade-finish","Finish",true,cx,|this,_,cx|this.go_start(cx)))).into_any_element()
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::maintain::UPDATE;
    #[test]
    fn upgrade_guide_is_bound_to_the_hub_and_version() {
        let address = "192.168.1.50";
        let info = HubInfo {
            address: address.into(),
            unit: None,
            tag: String::new(),
            mode: Mode::Current,
            platform: "v4".into(),
            kernel: String::new(),
            version: Some("4.0.0".into()),
        };
        let mut result = install::check_simulated(address).installed.unwrap();
        let mut guide = Guide::new(&info, &result).unwrap();
        assert_eq!(guide.stage, Stage::Matter);
        assert_eq!(guide.target.address, address);
        assert_eq!(guide.home, Home::Skipped);
        assert!(!guide.heard);
        assert_eq!(guide.remote_label(), "No USB update");
        guide.attempted = true;
        assert_eq!(guide.remote_label(), "Update unconfirmed");
        result.address = "192.168.1.51".into();
        assert!(Guide::new(&info, &result).is_none());
        result.address = address.into();
        result.version = Some("4.0.0".into());
        assert!(Guide::new(&info, &result).is_none());
        result.version = None;
        assert!(Guide::new(&info, &result).is_none());
    }

    #[test]
    fn saved_home_needs_a_successful_read() {
        assert_eq!(Home::checked(true, Some(2)), Home::Paired);
        assert_eq!(Home::checked(true, Some(0)), Home::Installed);
        assert_eq!(Home::checked(true, None), Home::Unconfirmed);
        assert_eq!(Home::checked(false, Some(1)), Home::Unconfirmed);
    }

    #[test]
    fn only_a_failed_final_check_can_resume_without_the_write_phases() {
        let mut run = InstallStep {
            list: &UPDATE,
            phases: vec![PhaseState::Done("ok".into()); UPDATE.len()],
            stop: Some(install::Stop::new("timeout", "")),
            ..Default::default()
        };
        assert!(!run.retry_check_only());
        *run.phases.last_mut().unwrap() = PhaseState::Failed;
        assert!(run.retry_check_only());
        run.phases[1] = PhaseState::Failed;
        assert!(!run.retry_check_only());
        run.phases.clear();
        assert!(!run.retry_check_only());
    }
}
