//! The process runner against tests/fake_install_hub.py, which plays the contract's scenarios.

use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Receiver};
use std::time::{Duration, Instant};

use hng_installer::contract::{
    AnswerValue, Event, LogLevel, LogSource, PromptEvent, PromptKind, Reply, ReplyError,
    ResultStatus, StepId, StepStatus,
};
use hng_installer::locate::{ask_version, Python};
use hng_installer::runner::{FailureCode, Installer, Launch, Output, ProcessInstaller, Run};

const TIMEOUT: Duration = Duration::from_secs(20);

fn fake_script() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../tests/fake_install_hub.py")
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

struct Started {
    run: Box<dyn Run>,
    outputs: Receiver<Output>,
}

fn start(scenario: &str) -> Started {
    let mut launch = Launch::python(&python(), &fake_script());
    launch.args.extend(["--scenario".into(), scenario.into()]);
    let (sender, outputs) = channel();
    let run = ProcessInstaller { launch }
        .start(Box::new(move |output| {
            let _ = sender.send(output);
        }))
        .expect("the fake starts");
    Started { run, outputs }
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
}

fn result_status(outputs: &[Output]) -> Option<ResultStatus> {
    match outputs.last()? {
        Output::Event {
            event: Event::Result(result),
        } => Some(result.status),
        _ => None,
    }
}

fn text(value: &str) -> AnswerValue {
    AnswerValue::Text(value.into())
}

#[test]
fn runs_a_whole_install_with_its_prompts() {
    let fake = start("ok");
    assert_eq!(fake.until_prompt().id, "link");
    fake.reply("link", text("usb"));
    assert_eq!(fake.until_prompt().id, "wifi_ssid");
    fake.reply("wifi_ssid", text("Home"));
    assert_eq!(fake.until_prompt().id, "wifi_password");
    fake.reply("wifi_password", text("hunter2"));
    let deploy = fake.until_prompt();
    assert_eq!(deploy.id, "deploy");
    fake.reply("deploy", AnswerValue::Bool(true));
    let outputs = fake.rest();
    assert_eq!(result_status(&outputs), Some(ResultStatus::Ok));

    let log = fake.run.log();
    // The fake's own report proves the password reached its stdin...
    assert!(log
        .iter()
        .any(|line| line.contains("password of 7 characters")));
    // ...and the log never holds it.
    assert!(log.iter().all(|line| !line.contains("hunter2")));
    // stderr is kept in the log too.
    assert!(log.iter().any(|line| line.contains("scenario ok")));
}

#[test]
fn refuses_an_answer_that_does_not_fit_the_prompt() {
    let fake = start("ok");
    fake.until_prompt();
    let wrong = Reply::Answer {
        id: "link".into(),
        value: text("serial"),
    };
    assert_eq!(
        fake.run.answer(&wrong),
        Err(ReplyError::Mismatch("link".into()))
    );
    let unknown = Reply::Answer {
        id: "wifi_password".into(),
        value: text("x"),
    };
    assert_eq!(
        fake.run.answer(&unknown),
        Err(ReplyError::NoSuchPrompt("wifi_password".into()))
    );
    fake.run.cancel();
    assert_eq!(fake.rest(), vec![Output::Stopped]);
}

#[test]
fn reports_a_failed_step_with_its_hint() {
    let fake = start("fail_root");
    let outputs = fake.rest();
    assert!(outputs.contains(&Output::Event {
        event: Event::Step(hng_installer::contract::StepEvent {
            id: StepId::Root,
            status: StepStatus::Failed,
            message: "The Hub did not answer".into(),
            percent: None,
        })
    }));
    let Some(Output::Event {
        event: Event::Result(result),
    }) = outputs.last()
    else {
        panic!("no result")
    };
    let error = result.error.as_ref().unwrap();
    assert_eq!(error.step, StepId::Root);
    assert!(error.hint.as_deref().unwrap().contains("retry"));
}

#[test]
fn cancels_at_the_wifi_prompt() {
    let fake = start("cancel_wifi");
    assert_eq!(fake.until_prompt().id, "wifi_ssid");
    fake.run
        .answer(&Reply::Cancel {
            id: "wifi_ssid".into(),
            cancel: true,
        })
        .unwrap();
    assert_eq!(result_status(&fake.rest()), Some(ResultStatus::Cancelled));
}

#[test]
fn resumes_with_skipped_steps() {
    let fake = start("resume");
    let prompt = fake.until_prompt();
    fake.reply(&prompt.id, AnswerValue::Bool(true));
    let outputs = fake.rest();
    let skipped: Vec<StepId> = outputs
        .iter()
        .filter_map(|output| match output {
            Output::Event {
                event: Event::Step(step),
            } if step.status == StepStatus::Skipped => Some(step.id),
            _ => None,
        })
        .collect();
    assert_eq!(skipped, [StepId::Root, StepId::Backup, StepId::Kernel6]);
    assert_eq!(result_status(&outputs), Some(ResultStatus::Ok));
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
                let value = match prompt.id.as_str() {
                    "link" => text("usb"),
                    "deploy" => AnswerValue::Bool(true),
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
    assert!(fake
        .run
        .log()
        .iter()
        .any(|line| line.contains("cat /proc/mtd")));
}

#[test]
fn reports_that_linux_6_18_is_required() {
    let fake = start("kernel6_required");
    let outputs = fake.rest();
    let Some(Output::Event {
        event: Event::Result(result),
    }) = outputs.last()
    else {
        panic!("no result")
    };
    let error = result.error.as_ref().unwrap();
    assert_eq!(
        (error.step, error.code.as_str()),
        (StepId::Kernel6, "kernel6_required")
    );
    assert!(error.hint.is_some());
}

#[test]
fn stops_at_an_invalid_line() {
    let fake = start("invalid_line");
    let outputs = fake.rest();
    // The fake sleeps after its bad line: only the runner ends it so soon.
    let Some(Output::Failure { code, detail }) = outputs.last() else {
        panic!("no failure: {outputs:?}")
    };
    assert_eq!(*code, FailureCode::InvalidLine);
    assert!(detail.starts_with("invalid line"));
    assert!(!fake.run.is_running());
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

#[test]
fn cancel_stops_a_busy_installer() {
    // As CI runners and some launchers do: the app's children must not inherit an ignored SIGINT.
    // SAFETY: signal(2) with SIG_IGN takes no pointers; the test binary never relies on SIGINT.
    #[cfg(unix)]
    unsafe {
        libc::signal(libc::SIGINT, libc::SIG_IGN);
    }
    let fake = start("hang");
    assert!(matches!(fake.next(), Output::Event { .. }));
    let asked = Instant::now();
    fake.run.cancel();
    assert_eq!(fake.rest(), vec![Output::Stopped]);
    // SIGINT ends it, not the kill that follows the grace period.
    assert!(asked.elapsed() < Duration::from_secs(4));
    assert!(!fake.run.is_running());
    assert_eq!(
        fake.run.answer(&Reply::Cancel {
            id: "link".into(),
            cancel: true
        }),
        Err(ReplyError::NotRunning)
    );
}

#[test]
fn shutdown_ends_the_installer_before_returning() {
    let fake = start("hang");
    fake.next();
    fake.run.shutdown();
    assert!(!fake.run.is_running());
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
    assert_eq!(result_status(&outputs), Some(ResultStatus::Ok));
    assert!(fake
        .run
        .log()
        .iter()
        .any(|line| line.contains("tool_confirm answered no")));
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
    assert_eq!(result_status(&outputs), Some(ResultStatus::Ok));
    let log = fake.run.log();
    assert!(log
        .iter()
        .any(|line| line.contains("password of 7 characters")));
    assert!(log.iter().all(|line| !line.contains("s3cret!")));
    assert!(log
        .iter()
        .any(|line| line.contains(r#"{"id":"fallback_wifi_password","value":"(hidden)"}"#)));
}

#[test]
fn reports_an_error_code_it_has_never_seen() {
    let fake = start("no_ssh_client");
    let outputs = fake.rest();
    let Some(Output::Event {
        event: Event::Result(result),
    }) = outputs.last()
    else {
        panic!("no result")
    };
    let error = result.error.as_ref().unwrap();
    assert_eq!(
        (error.step, error.code.as_str()),
        (StepId::Detect, "no_ssh_client")
    );
    assert_eq!(
        error.hint.as_deref(),
        Some("Install OpenSSH, then run the install again.")
    );
}
