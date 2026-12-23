//! The process runner against tests/fake_install_hub.py and tests/fake_install_remote.py, which play
//! the contract's scenarios with the scripts' own prompt ids and value types.

use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

use hng_installer::contract::{
    AnswerValue, Event, HubEvent, HubKind, LogLevel, LogSource, PromptEvent, PromptKind, Reply,
    ReplyError, ResultEvent, ResultStatus, Rollback, StepId, StepStatus,
};
use hng_installer::locate::{ask_version, Python};
use hng_installer::runner::{
    discover, usb_state, FailureCode, Installer, Launch, Output, ProcessInstaller, Run,
    StartOptions,
};

const TIMEOUT: Duration = Duration::from_secs(20);
/// The grace period of a stopped run in these tests, instead of the app's 70 s.
const TEST_GRACE: Duration = Duration::from_secs(3);

fn fake_script() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fake_install_hub.py")
}

fn fake_remote_script() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fake_install_remote.py")
}

fn fake_switch_script() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fake_remote_switch.py")
}

/// Any Python 3 runs the fake; the runner does not care which one.
fn python() -> Python {
    let candidates: &[(&str, &[&str])] = &[("python3", &[]), ("python", &[]), ("py", &["-3"])];
    candidates
        .iter()
        .find_map(|(program, args)| {
            let args: Vec<String> = args.iter().map(ToString::to_string).collect();
            let version = ask_version(Path::new(program), &args).filter(|v| v.0 == 3)?;
            Some(Python {
                program: program.into(),
                args,
                version,
            })
        })
        .expect("the runner tests need Python 3")
}

/// As CI runners and some launchers do: the app ignores SIGINT, and its children must not inherit
/// that, or Cancel would not reach Python.
fn ignore_sigint_like_ci() {
    #[cfg(unix)]
    {
        static ONCE: std::sync::Once = std::sync::Once::new();
        // SAFETY: signal(2) with SIG_IGN takes no pointers; the test binary never relies on SIGINT.
        ONCE.call_once(|| unsafe {
            libc::signal(libc::SIGINT, libc::SIG_IGN);
        });
    }
}

struct Started {
    run: Box<dyn Run>,
    outputs: Receiver<Output>,
}

fn start_with(scenario: &str, options: &StartOptions) -> Started {
    let script = match options {
        StartOptions::Hub { .. } => fake_script(),
        StartOptions::Remote { .. } => fake_remote_script(),
        StartOptions::Diagnose { .. } => fake_remote_script().with_file_name("fake_diagnose.py"),
    };
    let mut launch = Launch::python(&python(), &script, None, options);
    launch.args.extend(["--scenario".into(), scenario.into()]);
    start_launch(launch)
}

fn start_launch(launch: Launch) -> Started {
    ignore_sigint_like_ci();
    let (sender, outputs) = channel();
    let installer = ProcessInstaller {
        launch,
        grace: TEST_GRACE,
    };
    let run = installer
        .start(Box::new(move |output| {
            let _ = sender.send(output);
        }))
        .expect("the fake starts");
    Started { run, outputs }
}

fn start(scenario: &str) -> Started {
    start_with(scenario, &StartOptions::default())
}

impl Started {
    fn next(&self) -> Output {
        self.outputs
            .recv_timeout(TIMEOUT)
            .expect("an output within the timeout")
    }

    /// Outputs up to the next prompt, which is returned.
    fn until_prompt(&self) -> PromptEvent {
        loop {
            if let Output::Event {
                event: Event::Prompt(prompt),
            } = self.next()
            {
                return prompt;
            }
        }
    }

    /// Every output to the end of the run; asserts that nothing follows the last one.
    fn rest(&self) -> Vec<Output> {
        let mut outputs = Vec::new();
        loop {
            let output = self.next();
            let last = matches!(
                output,
                Output::Failure { .. }
                    | Output::Stopped
                    | Output::Event {
                        event: Event::Result(_)
                    }
            );
            outputs.push(output);
            if last {
                break;
            }
        }
        assert!(self
            .outputs
            .recv_timeout(Duration::from_millis(500))
            .is_err());
        outputs
    }

    fn reply(&self, id: &str, value: AnswerValue) {
        self.run
            .answer(&Reply::Answer {
                id: id.into(),
                value,
            })
            .expect("the answer is written");
    }

    fn logged(&self, text: &str) -> bool {
        self.run.log().iter().any(|line| line.contains(text))
    }
}

fn result(outputs: &[Output]) -> &ResultEvent {
    match outputs.last() {
        Some(Output::Event {
            event: Event::Result(result),
        }) => result,
        other => panic!("no result: {other:?}"),
    }
}

fn text(value: &str) -> AnswerValue {
    AnswerValue::Text(value.into())
}

fn yes() -> AnswerValue {
    AnswerValue::Bool(true)
}

#[test]
fn runs_a_whole_install_with_its_prompts() {
    let fake = start("ok");
    let method = fake.until_prompt();
    assert_eq!(method.id, "method");
    assert_eq!(method.default, Some(text("usb")));
    fake.reply("method", text("usb"));
    let wifi_setup = fake.until_prompt();
    // A confirm offers a boolean default, as install_hub.py sends it.
    assert_eq!(wifi_setup.default, Some(AnswerValue::Bool(false)));
    fake.reply("wifi_setup", yes());
    assert_eq!(fake.until_prompt().id, "wifi_ssid");
    fake.reply("wifi_ssid", text("Home"));
    assert_eq!(fake.until_prompt().id, "wifi_password");
    fake.reply("wifi_password", text("hunter2"));
    assert_eq!(fake.until_prompt().id, "battery");
    fake.reply("battery", yes());
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Ok);
    // The first boot's time against its limit reaches the window as it came.
    assert!(outputs.iter().any(|output| matches!(
        output,
        Output::Event { event: Event::Step(step) }
            if step.id == StepId::Kernel6 && step.elapsed_s == Some(42) && step.limit_s == Some(600)
    )));

    // The fake's own report proves the password reached its stdin...
    assert!(
        fake.logged("password of 7 characters"),
        "{:#?}",
        fake.run.log()
    );
    // ...and the log never holds it.
    assert!(fake.run.log().iter().all(|line| !line.contains("hunter2")));
    // stderr is kept in the log too.
    assert!(fake.logged("scenario ok"), "{:#?}", fake.run.log());
}

#[test]
fn runs_a_whole_remote_install_with_its_prompts() {
    let fake = start_with("ok", &StartOptions::Remote { skip_backup: false });
    let firmware = fake.until_prompt();
    assert_eq!(
        (firmware.id.as_str(), firmware.key.as_deref()),
        ("firmware_update", Some("prompt.firmware_update"))
    );
    fake.reply("firmware_update", AnswerValue::Bool(false));
    let switch = fake.until_prompt();
    assert_eq!(switch.default, Some(AnswerValue::Bool(false)));
    fake.reply("switch", yes());
    let outputs = fake.rest();
    let result = result(&outputs);
    assert_eq!(result.status, ResultStatus::Ok);
    let remote = result.remote.as_ref().unwrap();
    assert_eq!(remote.address, "192.168.2.1");
    assert_eq!(
        (remote.version.as_deref(), remote.paired),
        (Some("4.1.0"), true)
    );
    assert!(result.hub.is_none());
    // The remote's replies are debug lines of their own source.
    assert!(outputs.iter().any(|output| matches!(output,
        Output::Event { event: Event::Log(log) } if log.source == Some(LogSource::Remote))));
    // After the switch was answered: the rest of the remote's steps.
    let steps: Vec<StepId> = outputs
        .iter()
        .filter_map(|output| match output {
            Output::Event {
                event: Event::Step(step),
            } if step.status == StepStatus::Done => Some(step.id),
            _ => None,
        })
        .collect();
    assert_eq!(steps, [StepId::Kernel6, StepId::Deploy, StepId::Verify]);
}

#[test]
fn asks_the_remote_installer_whether_a_hub_is_on_usb() {
    for (hub, want) in [("1", true), ("0", false)] {
        std::env::set_var("FAKE_INSTALL_REMOTE_HUB", hub);
        let launch = Launch::usb_state(&python(), &fake_remote_script(), None);
        let usb = usb_state(&launch, TIMEOUT).expect("the fake runs");
        assert_eq!(usb.map(|usb| usb.hub), Some(want));
    }
    std::env::remove_var("FAKE_INSTALL_REMOTE_HUB");
}

#[test]
fn reports_a_failed_remote_step_with_its_hint() {
    let fake = start_with("no_answer", &StartOptions::Remote { skip_backup: false });
    let outputs = fake.rest();
    let error = result(&outputs).error.as_ref().unwrap();
    assert_eq!(
        (error.step, error.code.as_str(), error.hint_key.as_deref()),
        (StepId::Network, "no_answer", Some("hint.remote_no_answer"))
    );
}

/// As for the Hub: on Windows, Cancel ends the process tree at once, so no result is written.
#[cfg(unix)]
#[test]
fn cancel_stops_a_remote_install_with_its_own_result() {
    let fake = start_with("interrupted", &StartOptions::Remote { skip_backup: false });
    loop {
        if let Output::Event {
            event: Event::Step(step),
        } = fake.next()
        {
            if step.id == StepId::Root {
                break;
            }
        }
    }
    fake.run.cancel();
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    assert_eq!(result(&outputs).error.as_ref().unwrap().code, "interrupted");
}

#[test]
fn refuses_an_answer_that_does_not_fit_the_prompt() {
    let fake = start("ok");
    fake.until_prompt();
    let wrong = Reply::Answer {
        id: "method".into(),
        value: text("serial"),
    };
    assert_eq!(
        fake.run.answer(&wrong),
        Err(ReplyError::Mismatch("method".into()))
    );
    let unknown = Reply::Answer {
        id: "wifi_password".into(),
        value: text("x"),
    };
    assert_eq!(
        fake.run.answer(&unknown),
        Err(ReplyError::NoSuchPrompt("wifi_password".into()))
    );
}

#[test]
fn reports_a_failed_step_with_its_hint() {
    let fake = start("fail_root");
    let outputs = fake.rest();
    assert!(outputs.iter().any(|output| matches!(
        output,
        Output::Event { event: Event::Step(step) }
            if step.id == StepId::Root && step.status == StepStatus::Failed
    )));
    let error = result(&outputs).error.as_ref().unwrap();
    assert_eq!(error.step, StepId::Root);
    assert!(error
        .hint
        .as_deref()
        .unwrap()
        .contains("run the install again"));
    // The keys the window translates by, from the script to the window.
    assert_eq!(
        (error.key.as_deref(), error.hint_key.as_deref()),
        (Some("error.root_failed"), Some("hint.root_failed"))
    );
    assert_eq!(error.params.as_ref().unwrap()["status"], 1);
}

#[test]
fn cancels_at_the_wifi_prompt() {
    let fake = start("cancel_wifi");
    assert_eq!(fake.until_prompt().id, "wifi_setup");
    fake.reply("wifi_setup", yes());
    assert_eq!(fake.until_prompt().id, "wifi_ssid");
    fake.run
        .answer(&Reply::Cancel {
            id: "wifi_ssid".into(),
            cancel: true,
        })
        .unwrap();
    let outputs = fake.rest();
    let result = result(&outputs);
    assert_eq!(result.status, ResultStatus::Cancelled);
    assert_eq!(result.error.as_ref().unwrap().code, "cancelled");
}

#[test]
fn resumes_with_skipped_steps_on_the_hub_it_names() {
    let options = StartOptions::Hub {
        hub_ip: Some("192.0.2.10".into()),
        start_fresh: true,
        uboot_ng: false,
        skip_backup: false,
    };
    let fake = start_with("resume", &options);
    let mut skipped = Vec::new();
    loop {
        match fake.next() {
            Output::Event {
                event: Event::Step(step),
            } => {
                if step.id == StepId::Detect {
                    assert!(step.message.contains("192.0.2.10"), "{}", step.message);
                }
                if step.status == StepStatus::Skipped {
                    skipped.push(step.id);
                }
            }
            Output::Event {
                event: Event::Prompt(prompt),
            } => {
                fake.reply(&prompt.id, yes());
                break;
            }
            _ => {}
        }
    }
    assert_eq!(skipped, [StepId::Wifi, StepId::Root, StepId::Backup]);
    assert_eq!(result(&fake.rest()).status, ResultStatus::Ok);
    // The fake says on stderr what it was started with.
    assert!(
        fake.logged("hub-ip 192.0.2.10, start-fresh True"),
        "{:#?}",
        fake.run.log()
    );
}

#[test]
fn passes_debug_lines_on_with_their_source() {
    let fake = start("ok");
    let mut debug = Vec::new();
    loop {
        match fake.next() {
            Output::Event {
                event: Event::Log(log),
            } if log.level == LogLevel::Debug => debug.push(log),
            Output::Event {
                event: Event::Prompt(prompt),
            } => {
                let value = match prompt.kind {
                    // No to the battery question cancels the install: yes to it only.
                    PromptKind::Confirm => AnswerValue::Bool(prompt.id == "battery"),
                    PromptKind::Choice => text("usb"),
                    _ => text("x"),
                };
                fake.reply(&prompt.id, value);
            }
            Output::Event {
                event: Event::Result(_),
            } => break,
            other => assert!(matches!(other, Output::Event { .. }), "{other:?}"),
        }
    }
    let sources: Vec<_> = debug.iter().filter_map(|log| log.source).collect();
    for source in [
        LogSource::Usb,
        LogSource::Ssh,
        LogSource::Hub,
        LogSource::Http,
        LogSource::Tool,
    ] {
        assert!(sources.contains(&source), "no {source:?} line");
    }
    // The long reply arrives cut, as the script sends it.
    assert!(debug
        .iter()
        .any(|log| log.message.ends_with("(+2051 bytes)")));
    // And the run's log keeps every one of them.
    assert!(fake.logged("cat /proc/mtd"), "{:#?}", fake.run.log());
}

#[test]
fn reports_that_linux_6_18_is_required() {
    let fake = start("kernel6_required");
    let outputs = fake.rest();
    let error = result(&outputs).error.as_ref().unwrap();
    assert_eq!(
        (error.step, error.code.as_str()),
        (StepId::Kernel6, "kernel6_required")
    );
    assert!(error.hint.is_some());
}

#[test]
fn stops_at_an_invalid_line_and_logs_it() {
    let fake = start("invalid_line");
    let asked = Instant::now();
    let outputs = fake.rest();
    let Some(Output::Failure { code, detail }) = outputs.last() else {
        panic!("no failure: {outputs:?}")
    };
    assert_eq!(*code, FailureCode::InvalidLine);
    assert!(detail.starts_with("invalid line"));
    // The fake sleeps after its bad line: SIGINT ends it, not the kill after the grace period.
    assert!(
        asked.elapsed() < TEST_GRACE,
        "{:?} {:#?}",
        asked.elapsed(),
        fake.run.log()
    );
    // The log keeps the first 300 characters of the line.
    let refused = fake
        .run
        .log()
        .into_iter()
        .find_map(|line| Some(line.split_once("refused line: ")?.1.to_owned()))
        .expect("the refused line is logged");
    assert_eq!(refused, format!("Rooting the Hub{} …", ".".repeat(285)));
    assert!(!fake.run.is_running());
}

#[test]
fn lets_a_script_say_how_it_stopped_after_a_refused_line() {
    let fake = start("bad_line_in_deploy");
    #[cfg(unix)]
    let asked = Instant::now();
    let outputs = fake.rest();
    // The run fails on the refused line; what the script writes after it is no event.
    assert!(matches!(
        outputs.last(),
        Some(Output::Failure {
            code: FailureCode::InvalidLine,
            ..
        })
    ));
    assert!(!outputs.iter().any(|output| matches!(
        output,
        Output::Event {
            event: Event::Result(_)
        }
    )));
    assert!(
        fake.logged(r#"refused line: {"v": 1, "type": "prompt", "id": "icons""#),
        "{:#?}",
        fake.run.log()
    );
    // Its SIGINT handler ran to the end: stdout stayed open for its failed step and its result,
    // and it ended by itself, not by the kill after the grace period.
    #[cfg(unix)]
    {
        assert!(fake.logged("interrupted (SIGINT)"), "{:#?}", fake.run.log());
        assert!(
            fake.logged(r#""type": "result", "status": "cancelled""#),
            "{:#?}",
            fake.run.log()
        );
        assert!(
            asked.elapsed() < TEST_GRACE,
            "{:?} {:#?}",
            asked.elapsed(),
            fake.run.log()
        );
    }
}

#[test]
fn kills_a_script_that_ignores_sigint_after_a_refused_line() {
    let fake = start("deaf_bad_line");
    let asked = Instant::now();
    let outputs = fake.rest();
    assert!(matches!(
        outputs.last(),
        Some(Output::Failure {
            code: FailureCode::InvalidLine,
            ..
        })
    ));
    #[cfg(unix)]
    assert!(asked.elapsed() >= TEST_GRACE, "{:?}", asked.elapsed());
    let _ = asked;
}

#[test]
fn stops_at_an_unknown_version() {
    let fake = start("unknown_version");
    let outputs = fake.rest();
    assert_eq!(outputs.len(), 1);
    assert!(matches!(
        outputs[0],
        Output::Failure {
            code: FailureCode::UnsupportedVersion,
            ..
        }
    ));
}

#[test]
fn reports_an_exit_without_a_result() {
    let fake = start("no_result");
    let outputs = fake.rest();
    let Some(Output::Failure { code, detail }) = outputs.last() else {
        panic!("no failure")
    };
    assert_eq!(*code, FailureCode::NoResult);
    assert!(detail.contains('3'), "{detail}");
    assert!(fake
        .run
        .log()
        .iter()
        .any(|line| line.ends_with(&format!("]   {detail}"))));
}

/// Cancel sends SIGINT: the script unwinds and says how it stopped, as install_hub.py does.
#[cfg(unix)]
#[test]
fn cancel_lets_the_script_end_with_its_own_result() {
    let fake = start("interrupted");
    while !matches!(
        fake.next(),
        Output::Event { event: Event::Step(step) }
            if step.id == StepId::Kernel6 && step.status == StepStatus::Start
    ) {}
    let asked = Instant::now();
    fake.run.cancel();
    let outputs = fake.rest();
    let result = result(&outputs);
    assert_eq!(result.status, ResultStatus::Cancelled);
    let error = result.error.as_ref().unwrap();
    assert_eq!(error.code, "interrupted");
    assert!(error
        .hint
        .as_deref()
        .unwrap()
        .contains("do not restart the Hub"));
    assert!(
        asked.elapsed() < TEST_GRACE,
        "{:?} {:#?}",
        asked.elapsed(),
        fake.run.log()
    );
    assert!(!fake.run.is_running());
    assert_eq!(
        fake.run.answer(&Reply::Cancel {
            id: "battery".into(),
            cancel: true
        }),
        Err(ReplyError::NotRunning)
    );
}

#[test]
fn cancel_kills_a_script_that_ignores_sigint_after_the_grace_period() {
    let fake = start("deaf");
    fake.next();
    let asked = Instant::now();
    fake.run.cancel();
    assert_eq!(fake.rest(), vec![Output::Stopped]);
    // Unix waits the grace period first; Windows ends the tree at once.
    #[cfg(unix)]
    assert!(asked.elapsed() >= TEST_GRACE, "{:?}", asked.elapsed());
    let _ = asked;
}

/// While a tool runs a part a stop must not cut (a step event with `uncut`), the run is not killed,
/// past the grace period: it ends once the part has, with the script's own result (Unix) or by the
/// kill that waited for it (Windows).
#[test]
fn never_kills_the_run_while_the_kernel_is_written() {
    let fake = start("kernel6_slow_stop");
    while !matches!(
        fake.next(),
        Output::Event { event: Event::Step(step) } if step.uncut
    ) {}
    let asked = Instant::now();
    fake.run.cancel();
    let outputs = fake.rest();
    assert!(asked.elapsed() > TEST_GRACE, "{:?}", asked.elapsed());
    assert!(fake.logged("kernel written"), "{:#?}", fake.run.log());
    assert!(outputs.iter().any(|output| matches!(
        output,
        Output::Event { event: Event::Step(step) }
            if step.id == StepId::Kernel6 && step.status == StepStatus::Progress && !step.uncut
    )));
    #[cfg(unix)]
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    #[cfg(windows)]
    assert_eq!(outputs.last(), Some(&Output::Stopped));
}

/// What a process of tests/fake_remote_switch.py has beaten in `remote` so far (0: not started).
fn beats(remote: &Path, process: &str) -> u64 {
    std::fs::metadata(remote.join(format!("beat-{process}"))).map_or(0, |file| file.len())
}

/// Section 8.4 of #805: Skip while a backup runs. The tool sees the skip, asks as no other backup is
/// there, and the run goes on and says that there is no way back.
#[test]
fn skips_a_running_backup_and_leaves_no_file() {
    let options = StartOptions::Remote { skip_backup: false };
    let mut launch = Launch::python(&python(), &fake_remote_script(), None, &options);
    launch
        .args
        .extend(["--scenario".into(), "slow_backup".into()]);
    let skip_file = launch.skip_file.clone().unwrap();
    let fake = start_launch(launch);
    loop {
        if let Output::Event {
            event: Event::Step(step),
        } = fake.next()
        {
            if step.skippable {
                break;
            }
        }
    }
    fake.run.skip_backup().unwrap();
    fake.run
        .skip_backup()
        .expect("a second click changes nothing");
    let question = fake.until_prompt();
    assert!(question.label.contains("without a backup"));
    fake.reply(&question.id, yes());
    assert_eq!(fake.until_prompt().id, "switch");
    fake.reply("switch", yes());
    let outputs = fake.rest();
    let result = result(&outputs);
    assert_eq!(result.status, ResultStatus::Ok);
    assert_eq!(result.rollback, Some(Rollback::None));
    assert!(fake.logged("skipping the backup asked by the user"));
    assert!(!skip_file.exists());
}

/// A skip asked once the backup is over: nobody reads its file, the run's end removes it.
#[test]
fn a_skip_nobody_read_leaves_no_file() {
    let options = StartOptions::Remote { skip_backup: false };
    let mut launch = Launch::python(&python(), &fake_remote_script(), None, &options);
    launch
        .args
        .extend(["--scenario".into(), "interrupted".into()]);
    let skip_file = launch.skip_file.clone().unwrap();
    let fake = start_launch(launch);
    fake.next();
    fake.run.skip_backup().unwrap();
    assert!(skip_file.exists());
    fake.run.cancel();
    fake.rest();
    assert!(!skip_file.exists());
    fake.run.skip_backup().unwrap();
    assert!(!skip_file.exists(), "nor after the end");
}

/// Section 8.3 of #805: diagnostics run as an install does (a log to export, Cancel), but end with
/// findings instead of a device.
#[test]
fn diagnostics_send_their_findings() {
    let fake = start_with("ok", &StartOptions::Diagnose { hub_ip: None });
    let outputs = fake.rest();
    let checks = outputs
        .iter()
        .filter(|output| {
            matches!(
                output,
                Output::Event {
                    event: Event::Check(_)
                }
            )
        })
        .count();
    assert!(checks > 5, "{outputs:#?}");
    assert!(result(&outputs).diagnosed);
    assert!(fake.logged(r#""type":"check""#));
}

/// Issue #805: Cancel during the backup of a remote's switch to Linux 6.18 ends install_remote.py,
/// install_remote_kernel6.py and the ssh that reads the volume, on Windows too, and nothing is
/// written to the remote's "kernel" volume; the backup it cut is not left as a complete one (section
/// 8.4: the tool deletes it; Windows ends the tree at once, which can leave its `.partial` folder).
#[test]
fn cancel_during_the_switch_backup_ends_every_tool_and_writes_no_kernel() {
    let remote = tempfile::tempdir().unwrap();
    let mut launch = Launch::python(
        &python(),
        &fake_switch_script(),
        None,
        &StartOptions::Remote { skip_backup: false },
    );
    launch.args.extend([
        "--remote".into(),
        remote.path().to_string_lossy().into_owned(),
    ]);
    let fake = start_launch(launch);
    assert_eq!(fake.until_prompt().id, "switch");
    fake.reply("switch", yes());
    let started = Instant::now();
    while beats(remote.path(), "ssh") == 0 {
        assert!(
            started.elapsed() < TIMEOUT,
            "no backup: {:#?}",
            fake.run.log()
        );
        std::thread::sleep(Duration::from_millis(50));
    }
    fake.run.cancel();
    let outputs = fake.rest();
    // Unix: each tool ends its step on SIGINT and the script says so; Windows: the tree is ended.
    #[cfg(unix)]
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    #[cfg(windows)]
    assert_eq!(outputs.last(), Some(&Output::Stopped));
    let beaten = (beats(remote.path(), "tool"), beats(remote.path(), "ssh"));
    std::thread::sleep(Duration::from_secs(1));
    assert_eq!(
        (beats(remote.path(), "tool"), beats(remote.path(), "ssh")),
        beaten,
        "a tool still runs"
    );
    assert!(!remote.path().join("kernel-written").exists());
    let backups: Vec<String> = std::fs::read_dir(remote.path().join("backups"))
        .unwrap()
        .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
        .collect();
    assert!(
        backups.iter().all(|name| name.ends_with(".partial"))
            && (cfg!(windows) || backups.is_empty()),
        "{backups:?}"
    );
}

/// A SIGINT that lands just before install_hub.py reads an answer waits for a line: Cancel also
/// cancels the open prompt with the contract's cancel line, so the stop is clean and quick. On
/// Windows too, where the kill waits for the script then.
#[test]
fn cancel_reaches_a_script_waiting_for_an_answer() {
    let fake = start("prompt_misses_sigint");
    fake.until_prompt();
    let asked = Instant::now();
    fake.run.cancel();
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    assert!(asked.elapsed() < TEST_GRACE, "{:?}", asked.elapsed());
    assert!(
        fake.logged(r#"> {"id":"method","cancel":true}"#),
        "{:#?}",
        fake.run.log()
    );
    assert!(fake.logged("cancelled (method)"), "{:#?}", fake.run.log());
}

/// A stop right after an answer finds no prompt open: Cancel also ends the script's input, so the
/// prompt it asks next is cancelled too. Not on Windows: with no prompt open a tool may be
/// running, which only the kill stops there, at once.
#[cfg(unix)]
#[test]
fn cancel_reaches_a_script_that_asks_after_the_stop() {
    let fake = start("prompt_misses_sigint");
    fake.until_prompt();
    fake.reply("method", text("lan"));
    let asked = Instant::now();
    fake.run.cancel();
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    assert!(asked.elapsed() < TEST_GRACE, "{:?}", asked.elapsed());
    assert!(
        fake.logged("cancelled (the input ended)"),
        "{:#?}",
        fake.run.log()
    );
}

#[test]
fn shutdown_kills_a_script_that_ignores_sigint() {
    let fake = start("deaf");
    fake.next();
    fake.run.shutdown();
    assert_eq!(fake.rest(), vec![Output::Stopped]);
    assert!(!fake.run.is_running());
}

/// Closing the app stops the run as Cancel does: install_hub.py gets the time to let the tool
/// clean up and to write its own result.
#[cfg(unix)]
#[test]
fn shutdown_lets_the_script_end_with_its_own_result() {
    let fake = start("deploy_slow_stop");
    while !matches!(
        fake.next(),
        Output::Event { event: Event::Step(step) }
            if step.id == StepId::Deploy && step.status == StepStatus::Start
    ) {}
    fake.run.shutdown();
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Cancelled);
    assert!(
        fake.logged("starting the Hub's services again"),
        "{:#?}",
        fake.run.log()
    );
}

#[test]
fn dropping_the_run_stops_the_installer() {
    let fake = start("hang");
    fake.next();
    let Started { run, outputs } = fake;
    drop(run);
    let output = outputs.recv_timeout(TIMEOUT).expect("an output");
    assert_eq!(output, Output::Stopped);
}

/// A run dropped while the kernel is written (the app ends without its shutdown) is not killed:
/// the write ends, then on Unix the stop ends the run. On Windows, with no SIGINT, the script goes
/// on after the part, as after a crash of the app (the fake then idles until its own limit).
#[test]
fn dropping_the_run_never_cuts_the_kernel_write() {
    let fake = start("kernel6_slow_stop");
    while !matches!(
        fake.next(),
        Output::Event { event: Event::Step(step) } if step.uncut
    ) {}
    let Started { run, outputs } = fake;
    drop(run);
    let next = || outputs.recv_timeout(TIMEOUT).expect("an output");
    loop {
        match next() {
            Output::Event {
                event: Event::Step(step),
            } if step.id == StepId::Kernel6 && !step.uncut => break,
            Output::Event { .. } => {}
            other => panic!("the kernel write was cut: {other:?}"),
        }
    }
    #[cfg(unix)]
    loop {
        if let Output::Event {
            event: Event::Result(result),
        } = next()
        {
            assert_eq!(result.status, ResultStatus::Cancelled);
            break;
        }
    }
}

#[test]
fn relays_a_tool_question_by_its_kind_alone() {
    let fake = start("tool_confirm");
    let prompt = fake.until_prompt();
    assert_eq!(
        (prompt.id.as_str(), prompt.kind),
        ("tool_confirm", PromptKind::Confirm)
    );
    fake.reply("tool_confirm", AnswerValue::Bool(false));
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Ok);
    assert!(
        fake.logged("tool_confirm answered no"),
        "{:#?}",
        fake.run.log()
    );
}

#[test]
fn sends_the_fallback_wifi_password_but_never_logs_it() {
    let fake = start("fallback_wifi");
    assert_eq!(fake.until_prompt().id, "fallback_wifi_ssid");
    fake.reply("fallback_wifi_ssid", text("Guest"));
    let secret = fake.until_prompt();
    assert_eq!(
        (secret.id.as_str(), secret.kind),
        ("fallback_wifi_password", PromptKind::Secret)
    );
    fake.reply("fallback_wifi_password", text("s3cret!"));
    let outputs = fake.rest();
    assert_eq!(result(&outputs).status, ResultStatus::Ok);
    assert!(
        fake.logged("password of 7 characters"),
        "{:#?}",
        fake.run.log()
    );
    assert!(fake.run.log().iter().all(|line| !line.contains("s3cret!")));
    assert!(
        fake.logged(r#"{"id":"fallback_wifi_password","value":"(hidden)"}"#),
        "{:#?}",
        fake.run.log()
    );
}

#[test]
fn reports_an_error_code_it_has_never_seen() {
    let fake = start("no_ssh_client");
    let outputs = fake.rest();
    let error = result(&outputs).error.as_ref().unwrap();
    assert_eq!(
        (error.step, error.code.as_str()),
        (StepId::Detect, "no_ssh_client")
    );
    assert_eq!(
        error.hint.as_deref(),
        Some("Install OpenSSH, then run the install again.")
    );
}

/// `--discover` of the fake with the Hubs of `discovery`, given `timeout`.
fn discover_with(discovery: &str, timeout: Duration) -> Vec<HubEvent> {
    let mut launch = Launch::discover(&python(), &fake_script());
    launch.args.extend(["--discovery".into(), discovery.into()]);
    discover(&launch, timeout).expect("the fake starts")
}

fn hub(kind: HubKind, address: &str, name: &str, version: Option<&str>) -> HubEvent {
    HubEvent {
        kind,
        address: address.into(),
        name: name.into(),
        version: version.map(Into::into),
    }
}

#[test]
fn discover_names_the_hubs_in_the_scripts_order() {
    assert_eq!(
        discover_with("several", TIMEOUT),
        [
            hub(HubKind::Ng, "192.0.2.11", "Bedroom", Some("4.0.0")),
            hub(HubKind::Ng, "192.0.2.10", "Living Room", Some("4.1.0")),
            hub(
                HubKind::Stock,
                "192.0.2.20",
                "Harmony Hub",
                Some("4.15.600")
            ),
        ]
    );
    assert_eq!(
        discover_with("no_version", TIMEOUT),
        [
            hub(HubKind::Ng, "192.0.2.10", "Living Room", None),
            hub(HubKind::Stock, "192.0.2.20", "Harmony Hub", None),
        ]
    );
    assert_eq!(discover_with("none", TIMEOUT), []);
}

#[test]
fn discover_passes_over_lines_that_are_not_hub_events() {
    assert_eq!(
        discover_with("bad_lines", TIMEOUT),
        [hub(HubKind::Ng, "192.0.2.10", "Living Room", Some("4.1.0"))],
        "a log, a line that is not JSON, a Hub of an unknown kind"
    );
}

#[test]
fn discover_kills_a_search_that_hangs_and_keeps_what_it_found() {
    // 5 s: Python starting under load (a Windows runner with the other tests) took most of 2 s
    let started = Instant::now();
    let found = discover_with("hang", Duration::from_secs(5));
    assert_eq!(
        found,
        [hub(HubKind::Ng, "192.0.2.10", "Living Room", Some("4.1.0"))]
    );
    let took = started.elapsed();
    assert!(
        took >= Duration::from_secs(5) && took < Duration::from_secs(12),
        "{took:?}"
    );
}

#[test]
fn discover_says_when_the_script_cannot_start() {
    let mut launch = Launch::discover(&python(), &fake_script());
    launch.program = "/nonexistent/python".into();
    assert!(discover(&launch, TIMEOUT).is_err());
}
