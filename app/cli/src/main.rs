//! The `hng` command-line tool.
//!
//! The tool shares every device operation with the desktop app through
//! `hng-core`. It parses the global contract (commands, `--json`, exit
//! codes), finds Hubs on the network, verifies releases, reads a Hub's status
//! and, over USB, sets its Wi-Fi and installs an SSH key.

use std::io::{self, Write};
use std::path::PathBuf;
use std::process::ExitCode;
use std::time::Duration;

use clap::{Parser, Subcommand, ValueEnum};
use hng_core::error::{Error, EXIT_VERIFICATION_FAILED};
use hng_core::hub;
use hng_core::hub::ssh_key::PublicKey;
use hng_core::hub::wifi::{Credentials, Encryption};
use hng_core::output::{Output, OutputFormat};
use hng_core::release::{Channel, Keys, Platform, Source, Verifier};
use hng_core::version::VersionInfo;

/// Install and manage Harmony-NG devices.
#[derive(Debug, Parser)]
#[command(name = "hng", version)]
struct Cli {
    /// Print results as JSON instead of plain text.
    #[arg(long, global = true)]
    json: bool,

    #[command(subcommand)]
    command: Command,
}

#[derive(Debug, Subcommand)]
enum Command {
    /// Print version information.
    Version,

    /// Hub operations.
    Hub {
        #[command(subcommand)]
        command: HubCommand,
    },

    /// Release operations.
    Release {
        #[command(subcommand)]
        command: ReleaseCommand,
    },
}

#[derive(Debug, Subcommand)]
enum HubCommand {
    /// Report the state of a Hub.
    Status {
        /// Talk to the Hub over USB.
        #[arg(long, conflicts_with = "ip")]
        usb: bool,

        /// Talk to the Hub at this address, for example 192.168.1.10.
        #[arg(long, value_name = "ADDR")]
        ip: Option<String>,
    },

    /// Set the Wi-Fi network of a Hub on USB (2.4 GHz networks only).
    ///
    /// The password is asked without showing it. For scripts, put it in the
    /// environment variable HNG_WIFI_PASSWORD, or pass --password-stdin and
    /// write it on standard input. There is no option that takes the password
    /// itself: it would stay in the shell history and the process list.
    Wifi {
        /// The network's name.
        #[arg(long)]
        ssid: String,

        /// How the network is secured.
        #[arg(long, value_enum, ignore_case = true, default_value = "wpa2-psk")]
        encryption: EncryptionArg,

        /// Read the password from the first line of standard input.
        #[arg(long)]
        password_stdin: bool,

        /// How long to wait for the Hub to get an address, in seconds.
        #[arg(long, value_name = "SECONDS", default_value_t = 40)]
        wait: u64,
    },

    /// Install an SSH public key on a Harmony-NG Hub on USB.
    ///
    /// The Hub takes a key only when it has none (or to replace one installed
    /// over USB since it started), so it cannot take over a Hub that already
    /// has an owner. Ed25519 keys only: Dropbear on the Hub takes no other.
    SshKey {
        /// The public key file, such as ~/.ssh/id_ed25519.pub.
        #[arg(value_name = "PUBKEY")]
        key: PathBuf,
    },

    /// List the Harmony-NG Hubs that answer on the local network (mDNS).
    Discover {
        /// How long to listen for answers, in seconds.
        #[arg(
            long,
            value_name = "SECONDS",
            default_value_t = 3,
            value_parser = clap::value_parser!(u64).range(1..=60)
        )]
        wait: u64,
    },
}

/// The `--encryption` values, named as the Python tool and the Hub name them.
#[derive(Debug, Clone, Copy, ValueEnum)]
enum EncryptionArg {
    #[value(name = "wpa2-psk")]
    Wpa2Psk,
    #[value(name = "wpa-psk")]
    WpaPsk,
    #[value(name = "none")]
    None,
}

impl From<EncryptionArg> for Encryption {
    fn from(value: EncryptionArg) -> Self {
        match value {
            EncryptionArg::Wpa2Psk => Encryption::Wpa2Psk,
            EncryptionArg::WpaPsk => Encryption::WpaPsk,
            EncryptionArg::None => Encryption::Open,
        }
    }
}

/// The environment variable that may hold the Wi-Fi password.
const PASSWORD_ENV: &str = "HNG_WIFI_PASSWORD";

#[derive(Debug, Subcommand)]
enum ReleaseCommand {
    /// Check a release's signature and files: an offline bundle, a GitHub
    /// release, or the current release of an update channel.
    Verify {
        /// The offline bundle: a release's signed staging archive
        /// (ota-staging-v<version>.tar.gz).
        #[arg(value_name = "BUNDLE", conflicts_with_all = ["release", "source", "platform"])]
        bundle: Option<PathBuf>,

        /// Download this GitHub release, such as 4.0.0.
        #[arg(long, value_name = "VERSION", conflicts_with_all = ["source", "platform"])]
        release: Option<String>,

        /// The update channel: stable, beta, nightly, pr:<number> or
        /// branch:<name>.
        #[arg(long, default_value = "stable", value_parser = parse::<Channel>)]
        channel: Channel,

        /// The platform whose release branch to download, and which the
        /// release must be built for: v4 or v4-time64.
        #[arg(long, default_value = "v4", value_parser = parse::<Platform>)]
        platform: Platform,

        /// A mirror of the release branches, as the update source setting.
        #[arg(long, value_name = "URL")]
        source: Option<String>,
    },
}

/// Reads an argument with the type's own parser, whose message names the
/// valid values.
fn parse<T: std::str::FromStr<Err = Error>>(value: &str) -> Result<T, String> {
    value.parse().map_err(|error: Error| error.report().message)
}

fn main() -> ExitCode {
    // `args_os` rather than `args`: a non-UTF-8 argument must reach clap, which
    // reports it as a usage error instead of panicking here.
    let json = std::env::args_os().any(|argument| argument == "--json");

    let cli = match Cli::try_parse() {
        Ok(cli) => cli,
        Err(error) => return exit_on_parse_error(error, json),
    };

    match run(&cli) {
        Ok(code) => code,
        Err(error) => {
            print_error(&error, cli.json);
            ExitCode::from(error.exit_code())
        }
    }
}

/// Prints what `Cli::try_parse` returned. Help and version output go to stdout
/// with exit code 0; usage errors go to stderr with exit code 2, as the JSON
/// error object when `--json` was requested.
fn exit_on_parse_error(error: clap::Error, json: bool) -> ExitCode {
    if !error.use_stderr() {
        return match error.print() {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => exit_on_stdout_error(error, json),
        };
    }

    if json {
        let usage = Error::InvalidArguments {
            message: first_error_line(&error),
        };

        print_error(&usage, true);
        ExitCode::from(usage.exit_code())
    } else {
        // A usage message that cannot reach stderr still keeps clap's code.
        let _ = error.print();
        ExitCode::from(error.exit_code() as u8)
    }
}

/// Returns clap's first error line without its `error: ` prefix; the usage and
/// "For more information" lines belong to the plain-text output only.
fn first_error_line(error: &clap::Error) -> String {
    let text = error.to_string();
    let line = text.lines().next().unwrap_or_default();
    let line = line.trim();

    line.strip_prefix("error: ").unwrap_or(line).to_owned()
}

fn run(cli: &Cli) -> Result<ExitCode, Error> {
    match &cli.command {
        Command::Version => {
            print_result(&VersionInfo::current(), cli.json)?;
            Ok(ExitCode::SUCCESS)
        }
        Command::Hub { command } => match command {
            HubCommand::Status { usb, ip } => {
                if *usb {
                    print_result(&hub::status::over_usb()?, cli.json)?;
                    return Ok(ExitCode::SUCCESS);
                }
                if let Some(ip) = ip {
                    let host = hng_core::net::Host::parse(ip)?;
                    print_result(&hub::status::over_network(&host)?, cli.json)?;
                    return Ok(ExitCode::SUCCESS);
                }
                Err(hub_status_not_implemented())
            }
            HubCommand::Wifi {
                ssid,
                encryption,
                password_stdin,
                wait,
            } => hub_wifi(ssid, *encryption, *password_stdin, *wait, cli.json),
            HubCommand::SshKey { key } => {
                let text =
                    std::fs::read_to_string(key).map_err(|error| Error::InvalidArguments {
                        message: format!("cannot read {}: {error}", key.display()),
                    })?;
                let key = PublicKey::parse(&text).map_err(|error| Error::InvalidArguments {
                    message: format!("{}: {error}", key.display()),
                })?;
                print_result(&hub::ssh_key::install_over_usb(&key)?, cli.json)?;
                Ok(ExitCode::SUCCESS)
            }
            HubCommand::Discover { wait } => {
                print_result(&hub::discover(Duration::from_secs(*wait))?, cli.json)?;
                Ok(ExitCode::SUCCESS)
            }
        },
        Command::Release { command } => {
            let ReleaseCommand::Verify {
                bundle,
                release,
                channel,
                platform,
                source,
            } = command;
            let verifier = Verifier::new(Keys::project(), channel.clone());
            let work = std::env::temp_dir();
            let verified = match (bundle, release) {
                (Some(bundle), _) => verifier.open(bundle, &work)?,
                (None, Some(version)) => {
                    verifier.download(&Source::github_release(version)?, &work)?
                }
                (None, None) => {
                    let source = Source::for_channel(channel, *platform, source.as_deref())?;
                    verifier.download(&source, &work)?
                }
            };
            print_result(&verified, cli.json)?;
            Ok(ExitCode::SUCCESS)
        }
    }
}

fn hub_wifi(
    ssid: &str,
    encryption: EncryptionArg,
    password_stdin: bool,
    wait: u64,
    json: bool,
) -> Result<ExitCode, Error> {
    let encryption = Encryption::from(encryption);
    let password = if encryption == Encryption::Open {
        String::new()
    } else {
        wifi_password(ssid, password_stdin)?
    };
    let credentials =
        Credentials::new(ssid, &password, encryption).map_err(|error| Error::InvalidArguments {
            message: error.to_string(),
        })?;
    drop(password);
    // progress goes to stderr: stdout carries only the result
    let change = hub::wifi::set_over_usb(&credentials, Duration::from_secs(wait), || {
        if !json {
            let _ = writeln!(
                io::stderr().lock(),
                "Sending the settings for '{ssid}'; the Hub tests the network first (up to \
                 about 15 s)..."
            );
        }
    })?;
    finish_wifi_change(&change, json, io::stdout().lock())
}

fn finish_wifi_change(
    change: &hub::wifi::WifiChange,
    json: bool,
    mut out: impl Write,
) -> Result<ExitCode, Error> {
    if change.succeeded() {
        let format = if json {
            OutputFormat::Json
        } else {
            OutputFormat::Text
        };
        write_line(&mut out, &change.render(format)?)?;
        Ok(ExitCode::SUCCESS)
    } else if json {
        write_line(&mut out, &change.render(OutputFormat::Json)?)?;
        Ok(ExitCode::from(EXIT_VERIFICATION_FAILED))
    } else {
        Err(Error::CheckFailed {
            message: change.render_text(),
        })
    }
}

/// The Wi-Fi password: from standard input with `--password-stdin`, else
/// from `HNG_WIFI_PASSWORD`, else asked on the terminal without echo.
fn wifi_password(ssid: &str, from_stdin: bool) -> Result<String, Error> {
    if from_stdin {
        let mut line = String::new();
        io::stdin().read_line(&mut line).map_err(Error::Io)?;
        return Ok(line.trim_end_matches(['\r', '\n']).to_owned());
    }
    if let Ok(password) = std::env::var(PASSWORD_ENV) {
        return Ok(password);
    }
    rpassword::prompt_password(format!("Wi-Fi password for '{ssid}': ")).map_err(|error| {
        Error::InvalidArguments {
            message: format!(
                "cannot ask the password ({error}): set {PASSWORD_ENV} or pass --password-stdin"
            ),
        }
    })
}

fn hub_status_not_implemented() -> Error {
    Error::NotImplemented {
        feature: "hub status without an address: finding Hubs on the network (give --usb or \
                  --ip <addr>)"
            .to_owned(),
    }
}

fn print_result<T: Output>(value: &T, json: bool) -> Result<(), Error> {
    let format = if json {
        OutputFormat::Json
    } else {
        OutputFormat::Text
    };

    write_stdout(&value.render(format)?)
}

/// Writes one line to `out`. A broken pipe means the reader is gone, so the
/// tool ends quietly; any other write error is an I/O failure.
fn write_line(out: &mut impl Write, line: &str) -> Result<(), Error> {
    match writeln!(out, "{line}") {
        Ok(()) => Ok(()),
        Err(error) if error.kind() == io::ErrorKind::BrokenPipe => Ok(()),
        Err(error) => Err(Error::Io(error)),
    }
}

fn write_stdout(line: &str) -> Result<(), Error> {
    write_line(&mut io::stdout().lock(), line)
}

/// Reports a failed write on stdout, such as `hng version > /dev/full`.
fn exit_on_stdout_error(error: io::Error, json: bool) -> ExitCode {
    if error.kind() == io::ErrorKind::BrokenPipe {
        return ExitCode::SUCCESS;
    }

    let error = Error::Io(error);
    print_error(&error, json);
    ExitCode::from(error.exit_code())
}

/// Writes the error to stderr. A write failure is ignored: the exit code is the
/// answer, and there is nowhere left to report the failure.
fn print_error(error: &Error, json: bool) {
    let line = if json {
        error.report().to_json().ok()
    } else {
        None
    }
    .unwrap_or_else(|| format!("hng: {error}"));

    let _ = writeln!(io::stderr().lock(), "{line}");
}

#[cfg(test)]
mod tests {
    use super::*;
    use hng_core::hub::status::{System, Wifi};
    use hng_core::hub::wifi::{Outcome, WifiChange};
    use hng_core::usb::device::Model;

    fn sample_change(outcome: Outcome, last_error: Option<&str>) -> WifiChange {
        WifiChange {
            model: Model::Hub,
            system: System::HarmonyNg,
            requested: "Home".to_owned(),
            outcome,
            address_unchanged: false,
            wifi: Some(Wifi {
                network: Some("Old".to_owned()),
                state: "failed".to_owned(),
                address: Some("192.168.1.5".to_owned()),
                last_error: last_error.map(str::to_owned),
            }),
        }
    }

    #[test]
    fn finish_wifi_change_prints_json_on_failed_and_no_address_with_exit_10() {
        let failed = sample_change(Outcome::Failed, Some("wrong_password"));
        let mut buf = Vec::new();
        let code = finish_wifi_change(&failed, true, &mut buf).unwrap();
        assert_eq!(code, ExitCode::from(EXIT_VERIFICATION_FAILED));
        let value: serde_json::Value = serde_json::from_slice(&buf).unwrap();
        assert_eq!(value["outcome"], "failed");
        assert_eq!(value["wifi"]["last_error"], "wrong_password");
        assert_eq!(value["wifi"]["address"], "192.168.1.5");

        let mut text_buf = Vec::new();
        let err = finish_wifi_change(&failed, false, &mut text_buf).unwrap_err();
        assert!(text_buf.is_empty());
        assert_eq!(err.exit_code(), EXIT_VERIFICATION_FAILED);
        assert!(err.to_string().contains("wrong_password"));

        let no_addr = sample_change(Outcome::NoAddress, None);
        let mut buf = Vec::new();
        let code = finish_wifi_change(&no_addr, true, &mut buf).unwrap();
        assert_eq!(code, ExitCode::from(EXIT_VERIFICATION_FAILED));
        let value: serde_json::Value = serde_json::from_slice(&buf).unwrap();
        assert_eq!(value["outcome"], "no_address");

        let mut text_buf = Vec::new();
        let err = finish_wifi_change(&no_addr, false, &mut text_buf).unwrap_err();
        assert!(text_buf.is_empty());
        assert_eq!(err.exit_code(), EXIT_VERIFICATION_FAILED);
    }

    #[test]
    fn finish_wifi_change_prints_success_with_exit_0() {
        let connected = WifiChange {
            model: Model::Hub,
            system: System::HarmonyNg,
            requested: "Home".to_owned(),
            outcome: Outcome::Connected,
            address_unchanged: false,
            wifi: Some(Wifi {
                network: Some("Home".to_owned()),
                state: "connected".to_owned(),
                address: Some("192.168.1.20".to_owned()),
                last_error: None,
            }),
        };
        let mut buf = Vec::new();
        assert_eq!(
            finish_wifi_change(&connected, true, &mut buf).unwrap(),
            ExitCode::SUCCESS
        );
        let value: serde_json::Value = serde_json::from_slice(&buf).unwrap();
        assert_eq!(value["outcome"], "connected");

        let mut text_buf = Vec::new();
        assert_eq!(
            finish_wifi_change(&connected, false, &mut text_buf).unwrap(),
            ExitCode::SUCCESS
        );
        assert!(String::from_utf8(text_buf)
            .unwrap()
            .contains("192.168.1.20"));
    }
}
