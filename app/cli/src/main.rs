//! The `hng` command-line tool.
//!
//! The tool shares every device operation with the desktop app through
//! `hng-core`. This first milestone parses the global contract (commands,
//! `--json`, exit codes), finds Hubs on the network, verifies releases, and
//! reports the other device commands as not implemented yet.

use std::io::{self, Write};
use std::path::PathBuf;
use std::process::ExitCode;
use std::time::{Duration, Instant};

use clap::{Parser, Subcommand};
use hng_core::error::Error;
use hng_core::fastboot::{self, Outcome, Reply};
use hng_core::hub;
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

    /// Talk to U-Boot-NG, the recovery boot loader, in fastboot: over USB (Hub), or over UDP
    /// with --udp (Hub Pro 2400).
    Fastboot {
        /// The device's address on the network, such as 192.168.1.50 (a Hub Pro 2400): fastboot
        /// over UDP. Without it, the one device in fastboot on USB.
        #[arg(long, global = true, value_name = "ADDR")]
        udp: Option<String>,

        #[command(subcommand)]
        command: FastbootCommand,
    },
}

#[derive(Debug, Subcommand)]
enum FastbootCommand {
    /// List the devices in fastboot on USB and on the local network.
    Devices {
        /// How long to listen for answers on the network, in seconds.
        #[arg(
            long,
            value_name = "SECONDS",
            default_value_t = 2,
            value_parser = clap::value_parser!(u64).range(1..=30)
        )]
        wait: u64,
    },

    /// Print a fastboot variable, such as version-bootloader.
    Getvar {
        /// The variable.
        name: String,
    },

    /// Run a U-Boot command line (oem run:); its output shows on the serial console only.
    OemRun {
        /// The command line, such as `setenv bootargs console=ttyATH0,115200`.
        #[arg(required = true, num_args = 1.., allow_hyphen_values = true)]
        command: Vec<String>,
    },

    /// Send a file into the download buffer, as `fastboot stage`.
    Stage {
        /// The file.
        file: PathBuf,
    },

    /// Write a file to a partition of U-Boot-NG's layout: kernel or root.
    Flash {
        /// The partition.
        partition: String,
        /// The image.
        file: PathBuf,
    },

    /// Restart the device.
    Reboot {
        /// Restart into fastboot again.
        #[arg(long)]
        bootloader: bool,
    },

    /// Leave fastboot and boot Linux from the flash.
    Continue,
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
        Ok(()) => ExitCode::SUCCESS,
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

fn run(cli: &Cli) -> Result<(), Error> {
    match &cli.command {
        Command::Version => print_result(&VersionInfo::current(), cli.json),
        Command::Hub { command } => match command {
            HubCommand::Status { usb, ip } => {
                if *usb {
                    return print_result(&hub::status::over_usb()?, cli.json);
                }
                if let Some(ip) = ip {
                    let host = hng_core::net::Host::parse(ip)?;
                    return print_result(&hub::status::over_network(&host)?, cli.json);
                }
                Err(hub_status_not_implemented())
            }
            HubCommand::Discover { wait } => {
                print_result(&hub::discover(Duration::from_secs(*wait))?, cli.json)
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
            print_result(&verified, cli.json)
        }
        Command::Fastboot { udp, command } => run_fastboot(udp.as_deref(), command, cli.json),
    }
}

/// How long an `oem run:` may take: a `dhcp` without a link gives up after about 30 s.
const OEM_RUN_TIMEOUT: Duration = Duration::from_secs(120);

fn run_fastboot(udp: Option<&str>, command: &FastbootCommand, json: bool) -> Result<(), Error> {
    if let FastbootCommand::Devices { wait } = command {
        return print_result(&fastboot::devices(Duration::from_secs(*wait))?, json);
    }
    let mut fb = fastboot::open(udp)?;
    let started = Instant::now();
    let mut progress = progress_printer(json);
    let outcome = match command {
        FastbootCommand::Devices { .. } => unreachable!("listed above"),
        FastbootCommand::Getvar { name } => {
            let line = format!("getvar:{name}");
            let reply = fb.command(&line, fastboot::COMMAND_TIMEOUT)?;
            Outcome::new(line, reply, None, started)
        }
        FastbootCommand::OemRun { command } => {
            let line = command.join(" ");
            let reply = fb.oem_run(&line, OEM_RUN_TIMEOUT)?;
            Outcome::new(format!("oem run:{line}"), reply, None, started)
        }
        FastbootCommand::Stage { file } => {
            let data = std::fs::read(file).map_err(Error::Io)?;
            fb.download(&data, &mut progress)?;
            let reply = Reply {
                message: String::new(),
                info: Vec::new(),
            };
            let line = format!("download:{:08x}", data.len());
            Outcome::new(line, reply, Some(data.len() as u64), started)
        }
        FastbootCommand::Flash { partition, file } => {
            let data = std::fs::read(file).map_err(Error::Io)?;
            let reply = fb.flash(partition, &data, &mut progress)?;
            Outcome::new(
                format!("flash:{partition}"),
                reply,
                Some(data.len() as u64),
                started,
            )
        }
        FastbootCommand::Reboot { bootloader } => {
            let line = if *bootloader {
                "reboot-bootloader"
            } else {
                "reboot"
            };
            let reply = fb.command(line, fastboot::COMMAND_TIMEOUT)?;
            Outcome::new(line, reply, None, started)
        }
        FastbootCommand::Continue => {
            let reply = fb.command("continue", fastboot::COMMAND_TIMEOUT)?;
            Outcome::new("continue", reply, None, started)
        }
    };
    print_result(&outcome, json)
}

/// Prints the progress of a download to stderr in steps of 10 %, in text mode only.
fn progress_printer(json: bool) -> impl FnMut(u64, u64) {
    let mut shown = None;
    move |done, total| {
        let percent = if total == 0 { 100 } else { done * 100 / total };
        if json || shown.is_some_and(|last| percent < last + 10 && percent != 100) {
            return;
        }
        if shown != Some(percent) {
            shown = Some(percent);
            let _ = writeln!(io::stderr().lock(), "sending: {percent} % of {total} bytes");
        }
    }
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

/// Writes one line to stdout. A broken pipe means the reader is gone, so the
/// tool ends quietly; any other write error is an I/O failure.
fn write_stdout(line: &str) -> Result<(), Error> {
    let mut stdout = io::stdout().lock();
    match writeln!(stdout, "{line}") {
        Ok(()) => Ok(()),
        Err(error) if error.kind() == io::ErrorKind::BrokenPipe => Ok(()),
        Err(error) => Err(Error::Io(error)),
    }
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
