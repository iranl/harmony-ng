//! The `hng` command-line tool.
//!
//! The tool shares every device operation with the desktop app through
//! `hng-core`. This first milestone parses the global contract (commands,
//! `--json`, exit codes) and reports the device commands as not implemented
//! yet.

use std::process::ExitCode;

use clap::{Parser, Subcommand};
use hng_core::error::Error;
use hng_core::output::{Output, OutputFormat};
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
}

fn main() -> ExitCode {
    let json = std::env::args().any(|argument| argument == "--json");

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
        let _ = error.print();
        return ExitCode::SUCCESS;
    }

    if json {
        let usage = Error::InvalidArguments {
            message: first_error_line(&error),
        };

        print_error(&usage, true);
        ExitCode::from(usage.exit_code())
    } else {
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
        Command::Hub { command } => {
            let HubCommand::Status { usb, ip } = command;
            Err(hub_status_not_implemented(*usb, ip.as_deref()))
        }
    }
}

fn hub_status_not_implemented(usb: bool, ip: Option<&str>) -> Error {
    let target = match (usb, ip) {
        (true, _) => "over USB".to_owned(),
        (false, Some(address)) => format!("at {address}"),
        (false, None) => "over USB or the network".to_owned(),
    };

    Error::NotImplemented {
        feature: format!("hub status {target}"),
    }
}

fn print_result<T: Output>(value: &T, json: bool) -> Result<(), Error> {
    let format = if json {
        OutputFormat::Json
    } else {
        OutputFormat::Text
    };

    println!("{}", value.render(format)?);
    Ok(())
}

fn print_error(error: &Error, json: bool) {
    if json {
        match error.report().to_json() {
            Ok(report) => eprintln!("{report}"),
            Err(_) => eprintln!("hng: {error}"),
        }
    } else {
        eprintln!("hng: {error}");
    }
}
