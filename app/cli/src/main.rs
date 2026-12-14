//! The `hng` command-line tool.
//!
//! The tool shares every device operation with the desktop app through
//! `hng-core`. Milestone M1: `hub status --usb` reads a Hub over USB; from
//! M2, `hub wifi` sets its Wi-Fi, `hub ssh-key` installs an SSH key and
//! `hub root` roots a stock Hub, all over USB, `hub backup` saves a rooted
//! stock Hub over SSH and `hub system` switches it to the Linux 6.18 system. The other device commands report
//! themselves as not implemented yet.

use std::io::{self, IsTerminal, Write};
use std::process::ExitCode;

use clap::{Parser, Subcommand, ValueEnum};
use hng_core::error::Error;
use hng_core::hub::ssh_key::PublicKey;
use hng_core::hub::wifi::{Credentials, Encryption};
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

    /// Release files: check a download.
    Release {
        #[command(subcommand)]
        command: ReleaseCommand,
    },
}

#[derive(Debug, Subcommand)]
enum ReleaseCommand {
    /// Check a downloaded release file against the release's signed SHA-256 list.
    ///
    /// Looks for sha256sums.txt and sha256sums.txt.sig next to the file:
    /// download them from the same release. A list without a signature (a
    /// release from before signed lists) shows the file is not damaged, not
    /// who made it; the result says so.
    Verify {
        /// The downloaded file, such as harmony-hub-v4.2.0.zip.
        #[arg(value_name = "FILE")]
        file: std::path::PathBuf,

        /// The checksum list, when it is not next to the file.
        #[arg(long, value_name = "PATH")]
        sums: Option<std::path::PathBuf>,

        /// The signature, when it is not the list's path with .sig.
        #[arg(long, value_name = "PATH")]
        signature: Option<std::path::PathBuf>,

        /// Fail when the list is not signed.
        #[arg(long)]
        require_signature: bool,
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

    /// Install an SSH public key on a Harmony-NG Hub on USB.
    ///
    /// The Hub takes a key only when it has none (or to replace one installed
    /// over USB since it started), so it cannot take over a Hub that already
    /// has an owner. Ed25519 keys only: Dropbear on the Hub takes no other.
    SshKey {
        /// The public key file, such as ~/.ssh/id_ed25519.pub.
        #[arg(value_name = "PUBKEY")]
        key: std::path::PathBuf,
    },

    /// Root a Hub on the stock firmware, over USB: it lets this computer in over SSH.
    ///
    /// Stages Dropbear (an SSH server) with your public key, arms the stock
    /// system's boot trigger and restarts the Hub; the Hub then starts SSH on
    /// port 22, for key logins only. Nothing of the stock firmware is replaced,
    /// and `hng` asks nothing: pass --yes to go ahead.
    Root {
        /// The public key to let in (Ed25519). By default this computer's
        /// harmony_owner key in ~/.ssh, made when there is none.
        #[arg(long, value_name = "PUBKEY")]
        pubkey: Option<std::path::PathBuf>,

        /// The Hub's address, to wait for SSH after the restart; by default the
        /// address the Hub reports on USB.
        #[arg(long, value_name = "ADDR")]
        ip: Option<String>,

        /// Stage and arm only: SSH starts at the Hub's next restart.
        #[arg(long)]
        no_reboot: bool,

        /// Go ahead: without it nothing is sent to the Hub.
        #[arg(long)]
        yes: bool,
    },

    /// Back up everything of a rooted stock Hub (/cache and /data), over SSH.
    ///
    /// Saves backups/stock_hub_backup_<date>.tar (UTC) in the Harmony-NG folder,
    /// where tools/restore_stock.py finds it, and makes golden_hub_backup.tar when
    /// there is none. An existing stock_hub_backup_latest.tar is kept unless
    /// --update-latest. Changes nothing on the Hub: a BusyBox staged in /tmp for
    /// the copy is removed at the end. A Hub that is not stock any more is refused.
    Backup {
        /// The Hub's address.
        ip: String,

        /// Where to save; by default backups/ of the Harmony-NG folder (found from
        /// here or from hng's own folder), else ./backups.
        #[arg(long, value_name = "DIR")]
        dir: Option<std::path::PathBuf>,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// The stock BusyBox to stage when the Hub has none that works; by default
        /// HNG_STOCK_BUSYBOX, else tools/bin/busybox of the Harmony-NG folder.
        #[arg(long, value_name = "FILE")]
        busybox: Option<std::path::PathBuf>,

        /// Replace stock_hub_backup_latest.tar with this backup.
        #[arg(long)]
        update_latest: bool,
    },

    /// Install or update the Linux 6.18 system on a Hub, over SSH.
    ///
    /// What it does depends on what the Hub runs. A rooted stock Hub: the switch (the raw
    /// partitions backed up to backups/<hub>-<date>/, which `hng hub rollback` writes
    /// back; the root file system image staged, the 6.18 kernel written, the restart and
    /// the wait for the first boot). A Hub on 6.18: the update, which writes the kernel
    /// and the root file system only where they differ from these images (nothing at
    /// all, no restart, when both match; --force writes both). A Hub on 6.18 with the
    /// old flash layout: the move to one data partition. Harmony-NG itself comes after,
    /// with `hng hub deploy` (or `hng hub update` does both). Power the Hub from a
    /// laptop on battery or a power bank: power lost while the kernel is written or at
    /// the first boot can leave a Hub that needs the serial console. Without --yes the
    /// Hub is checked and what would change is said; nothing changes.
    System {
        /// The Hub's address.
        ip: String,

        /// The folder with harmony-hub-flash.uImage, harmony-hub-rootfs.sqfs and
        /// static/hub_util; by default kernel6/ of the Harmony-NG folder (or
        /// build/output/kernel6 of a checkout).
        #[arg(long, value_name = "DIR")]
        files: Option<std::path::PathBuf>,

        /// Where the partition backup goes; by default backups/ of the Harmony-NG folder.
        #[arg(long, value_name = "DIR")]
        dir: Option<std::path::PathBuf>,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Update: write the kernel and the root file system also when the Hub's
        /// partitions hold them.
        #[arg(long)]
        force: bool,

        /// Go ahead: without it nothing on the Hub changes.
        #[arg(long)]
        yes: bool,
    },

    /// Update a Hub that runs Harmony-NG to the release this runs from, over SSH.
    ///
    /// Backs up the Hub's setup, updates its system where it differs from the release
    /// (`hng hub system`: then a restart and the wait for the Hub), and brings
    /// Harmony-NG to the release (`hng hub deploy`: only the files that differ). Without
    /// --yes the Hub is checked and what would change is said; nothing changes.
    Update {
        /// The Hub's address.
        ip: String,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Go ahead: without it nothing on the Hub changes.
        #[arg(long)]
        yes: bool,
        /// If space is low, save and verify the icon archive here and restore after reboot.
        #[arg(long, requires = "yes")]
        use_icon_space: bool,
    },

    /// Put a Hub on the Linux 6.18 system back on the stock firmware, over SSH.
    ///
    /// Writes back the kernel, root, data and cache partitions the switch saved
    /// (backups/<hub>-<date>/): the Hub is as it was at the switch, and what changed
    /// since is lost. The images go to the Hub's RAM first and are checked there; then
    /// the Hub's rescue tool writes them (about 15 minutes) and restarts. Do not cut the
    /// power until the Hub runs the stock firmware. Without --yes the files and the Hub
    /// are checked; nothing changes.
    Rollback {
        /// The Hub's address.
        ip: String,

        /// The switch's backup folder; by default the newest complete one of this Hub
        /// in backups/ of the Harmony-NG folder.
        #[arg(long, value_name = "DIR")]
        backup: Option<std::path::PathBuf>,

        /// For a backup without data.bin and cache.bin: erase the data and cache
        /// partitions instead (the stock firmware then starts like a new Hub).
        #[arg(long)]
        factory_fresh: bool,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Go ahead: without it nothing on the Hub changes.
        #[arg(long)]
        yes: bool,
    },

    /// Put a stock backup back on a Hub on the stock firmware, over SSH.
    ///
    /// For a Hub that runs Logitech's firmware and answers SSH: one rooted with
    /// `hng hub root` (a Hub reset to its factory state: root it first) or put back with
    /// `hng hub rollback`. Stops every program but the SSH server, empties /cache, writes
    /// the backup's /cache and /data and restarts the Hub into the stock firmware with
    /// that setup. Without --yes the backup is checked; nothing on the Hub changes.
    RestoreStock {
        /// The Hub's address.
        ip: String,

        /// The stock backup (a .tar); by default the one tools/restore_stock.py takes:
        /// stock_hub_backup_latest.tar, else the newest of this Hub, in backups/.
        #[arg(long, value_name = "TAR")]
        backup: Option<std::path::PathBuf>,

        /// A copy of the stock files (stock_resources_<mac>.tar), for a Hub whose
        /// /data/resources was emptied; by default one is looked for when needed.
        #[arg(long, value_name = "TAR")]
        stock_resources: Option<std::path::PathBuf>,

        /// Also remove the SSH server: the Hub is left as Logitech made it.
        #[arg(long)]
        pure_stock: bool,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Go ahead: without it nothing on the Hub changes.
        #[arg(long)]
        yes: bool,
    },

    /// Install Harmony-NG on a Hub on the Linux 6.18 system, over SSH.
    ///
    /// Backs up the Hub's setup to backups/ of the Harmony-NG folder, stops its
    /// services, copies the programs, scripts, settings, web UI and icons (each only
    /// when it differs from the Hub's copy, checked with MD5 on the Hub), and starts
    /// the services again. Whatever ends it early, the services are started again.
    /// The files come from the Harmony-NG folder this runs from (a release, or a
    /// checkout's payload/). A Hub on the stock kernel is refused: switch it first
    /// with `hng hub system`. The Logitech setup on a Hub that has no Harmony-NG
    /// setup yet (its devices, activities and remote maps) is brought in, unless
    /// --start-fresh leaves it out.
    Deploy {
        /// The Hub's address.
        ip: String,

        /// The Harmony-NG folder to deploy from; by default the one found from here
        /// or from hng's own folder.
        #[arg(long, value_name = "DIR")]
        from: Option<std::path::PathBuf>,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Leave out the Logitech setup already on the Hub (a second-hand Hub's
        /// devices and activities), now and in later deploys.
        #[arg(long, conflicts_with = "import_stock_setup")]
        start_fresh: bool,

        /// Bring in the Logitech setup an earlier --start-fresh left out.
        #[arg(long)]
        import_stock_setup: bool,

        /// Deploy without backing up the Hub's setup first.
        #[arg(long)]
        no_backup: bool,

        /// Do not compare the Hub's kernel and root file system with the images
        /// in the Harmony-NG folder first.
        #[arg(long)]
        skip_kernel_check: bool,
    },

    /// Put a Hub's setup back from one of its setup backups, over SSH.
    ///
    /// The backups are the ones `hng hub deploy` takes (backups/hub_backup_<mac>_<date>.tar
    /// in the Harmony-NG folder); by default the newest of this Hub. Only the setup
    /// goes back: devices, activities, settings, remote maps, Bluetooth keys, the web
    /// UI's users and sign-in, custom icons and the plugins' data. Never the programs,
    /// the plugins themselves or who can log in over SSH; the network settings only
    /// with --network. The Hub's current setup is backed up first, and Harmony-NG is
    /// started again whatever happens. A backup of another Hub is refused unless
    /// --other-hub.
    RestoreSetup {
        /// The Hub's address.
        ip: String,

        /// The setup backup to put back; by default this Hub's newest in backups/.
        #[arg(long, value_name = "TAR")]
        backup: Option<std::path::PathBuf>,

        /// Where to look for backups and save the backup of the current setup; by
        /// default backups/ of the Harmony-NG folder.
        #[arg(long, value_name = "DIR")]
        dir: Option<std::path::PathBuf>,

        /// The private key to log in with; by default this computer's newest
        /// harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Also put back the Ethernet and Wi-Fi settings.
        #[arg(long)]
        network: bool,

        /// Allow a backup of another Hub (its id, remotes and Bluetooth keys come too).
        #[arg(long)]
        other_hub: bool,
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

    /// Reset or turn off Hub web UI sign-in over SSH (owner lockout recovery).
    ///
    /// Connects over SSH as root using your owner key and runs `hub_user.sh`
    /// on the Hub. Pass --disable to turn sign-in off, or set an admin account
    /// (default username: admin) with --password-stdin or an interactive prompt.
    ResetAuth {
        /// The Hub's address, for example 192.168.1.10.
        #[arg(long, value_name = "IP")]
        host: String,

        /// The private SSH key to log in with; by default this computer's
        /// newest harmony_owner key in ~/.ssh.
        #[arg(long, value_name = "KEY")]
        key: Option<std::path::PathBuf>,

        /// Turn sign-in off on the Hub while keeping stored accounts.
        #[arg(long, conflicts_with_all = ["username", "password_stdin"])]
        disable: bool,

        /// Admin account name to create or update (default: admin).
        #[arg(long, value_name = "USER")]
        username: Option<String>,

        /// Read the new admin password from standard input (first line).
        #[arg(long)]
        password_stdin: bool,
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
        Command::Release {
            command:
                ReleaseCommand::Verify {
                    file,
                    sums,
                    signature,
                    require_signature,
                },
        } => {
            let verified = hng_core::release::verify(&hng_core::release::Request {
                asset: file.clone(),
                sums: sums.clone(),
                signature: signature.clone(),
                require_signature: *require_signature,
            })?;
            print_result(&verified, cli.json)
        }
        Command::Hub {
            command: HubCommand::Status { usb, ip },
        } => {
            if *usb {
                let status = hng_core::hub::status::over_usb()?;
                return print_result(&status, cli.json);
            }
            if let Some(ip) = ip {
                let host = hng_core::net::Host::parse(ip)?;
                let status = hng_core::hub::status::over_network(&host)?;
                return print_result(&status, cli.json);
            }
            Err(hub_status_not_implemented())
        }
        Command::Hub {
            command: HubCommand::SshKey { key },
        } => {
            let text = std::fs::read_to_string(key).map_err(|error| Error::InvalidArguments {
                message: format!("cannot read {}: {error}", key.display()),
            })?;
            let key = PublicKey::parse(&text).map_err(|error| Error::InvalidArguments {
                message: format!("{}: {error}", key.display()),
            })?;
            let installed = hng_core::hub::ssh_key::install_over_usb(&key)?;
            print_result(&installed, cli.json)
        }
        Command::Hub {
            command:
                HubCommand::Root {
                    pubkey,
                    ip,
                    no_reboot,
                    yes,
                },
        } => hub_root(pubkey.as_deref(), ip.as_deref(), *no_reboot, *yes, cli.json),
        Command::Hub {
            command:
                HubCommand::Backup {
                    ip,
                    dir,
                    key,
                    busybox,
                    update_latest,
                },
        } => hub_backup(
            ip,
            dir.as_deref(),
            key.as_deref(),
            busybox.as_deref(),
            *update_latest,
            cli.json,
        ),
        Command::Hub {
            command:
                HubCommand::System {
                    ip,
                    files,
                    dir,
                    key,
                    force,
                    yes,
                },
        } => hub_system(
            ip,
            files.as_deref(),
            dir.as_deref(),
            key.as_deref(),
            (*force, *yes),
            cli.json,
        )
        .map(|_| ()),
        Command::Hub {
            command:
                HubCommand::Update {
                    ip,
                    key,
                    yes,
                    use_icon_space,
                },
        } => hub_update(ip, key.as_deref(), *yes, *use_icon_space, cli.json),
        Command::Hub {
            command:
                HubCommand::Rollback {
                    ip,
                    backup,
                    factory_fresh,
                    key,
                    yes,
                },
        } => hub_rollback(
            ip,
            backup.as_deref(),
            *factory_fresh,
            key.as_deref(),
            *yes,
            cli.json,
        ),
        Command::Hub {
            command:
                HubCommand::RestoreStock {
                    ip,
                    backup,
                    stock_resources,
                    pure_stock,
                    key,
                    yes,
                },
        } => hub_restore_stock(
            ip,
            backup.as_deref(),
            stock_resources.as_deref(),
            *pure_stock,
            key.as_deref(),
            *yes,
            cli.json,
        ),
        Command::Hub {
            command:
                HubCommand::Deploy {
                    ip,
                    from,
                    key,
                    start_fresh,
                    import_stock_setup,
                    no_backup,
                    skip_kernel_check,
                },
        } => hub_deploy(
            ip,
            from.as_deref(),
            key.as_deref(),
            DeployChoices {
                start_fresh: *start_fresh,
                import_stock_setup: *import_stock_setup,
                no_backup: *no_backup,
                kernel_check: !*skip_kernel_check,
            },
            cli.json,
        ),
        Command::Hub {
            command:
                HubCommand::RestoreSetup {
                    ip,
                    backup,
                    dir,
                    key,
                    network,
                    other_hub,
                },
        } => hub_restore_setup(
            ip,
            backup.as_deref(),
            dir.as_deref(),
            key.as_deref(),
            (*network, *other_hub),
            cli.json,
        ),
        Command::Hub {
            command:
                HubCommand::Wifi {
                    ssid,
                    encryption,
                    password_stdin,
                    wait,
                },
        } => {
            let encryption = Encryption::from(*encryption);
            let password = if encryption == Encryption::Open {
                String::new()
            } else {
                wifi_password(ssid, *password_stdin)?
            };
            let credentials = Credentials::new(ssid, &password, encryption).map_err(|error| {
                Error::InvalidArguments {
                    message: error.to_string(),
                }
            })?;
            drop(password);
            // progress goes to stderr: stdout carries only the result
            let json = cli.json;
            let change = hng_core::hub::wifi::set_over_usb(
                &credentials,
                std::time::Duration::from_secs(*wait),
                || {
                    if !json {
                        let _ = writeln!(
                            io::stderr().lock(),
                            "Sending the settings for '{ssid}'; the Hub tests the network \
                             first (up to about 15 s)..."
                        );
                    }
                },
            )?;
            if change.succeeded() {
                print_result(&change, cli.json)
            } else {
                Err(Error::VerificationFailed {
                    message: change.render_text(),
                })
            }
        }
        Command::Hub {
            command:
                HubCommand::ResetAuth {
                    host,
                    key,
                    disable,
                    username,
                    password_stdin,
                },
        } => hub_reset_auth(
            host,
            key.as_deref(),
            *disable,
            username.as_deref(),
            *password_stdin,
            cli.json,
        ),
    }
}

/// `hng hub root`: everything that can be checked here is, before USB is opened.
fn hub_root(
    pubkey: Option<&std::path::Path>,
    ip: Option<&str>,
    no_reboot: bool,
    yes: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::root::{self, SshWait, Stage};

    let host = ip.map(hng_core::net::Host::parse).transpose()?;
    if !yes {
        return Err(Error::InvalidArguments {
            message: "rooting changes the Hub (Dropbear staged, the boot trigger armed, a \
                      restart): run again with --yes to go ahead"
                .to_owned(),
        });
    }
    let key = match pubkey {
        Some(path) => {
            let text = std::fs::read_to_string(path).map_err(|error| Error::InvalidArguments {
                message: format!("cannot read {}: {error}", path.display()),
            })?;
            PublicKey::parse(&text).map_err(|error| Error::InvalidArguments {
                message: format!("{}: {error}", path.display()),
            })?
        }
        None => {
            let owner = hng_core::owner_key::find_or_create(&hng_core::owner_key::ssh_dir()?)?;
            note(
                json,
                &format!(
                    "{} the key {}",
                    if owner.created { "Made" } else { "Using" },
                    owner.public_path.display()
                ),
            );
            owner.public
        }
    };

    let mut last_tenth = None;
    let mut rooted = root::root_over_usb(&key, !no_reboot, &mut |stage| match stage {
        Stage::Staging { sent, total } => {
            let tenth = sent * 10 / total.max(1);
            if last_tenth != Some(tenth) {
                last_tenth = Some(tenth);
                note(json, &format!("Staging Dropbear: {}%", tenth * 10));
            }
        }
        Stage::Arming => note(json, "Arming the boot trigger"),
        Stage::Restarting => note(json, "Restarting the Hub"),
    })?;

    let wait_at = match (&host, rooted.address.as_deref()) {
        (Some(host), _) => Some(host.clone()),
        (None, Some(address)) => hng_core::net::Host::parse(address).ok(),
        (None, None) => None,
    };
    if rooted.restarted {
        if let Some(host) = wait_at {
            note(json, "Waiting for SSH (up to about two minutes)");
            let wait = root::wait_for_ssh(&host)?;
            let host = host.as_str();
            rooted.address = Some(host.to_owned());
            rooted.ssh = Some(wait);
            match wait {
                SshWait::Up => {}
                SshWait::NeverWentDown => {
                    return Err(Error::VerificationFailed {
                        message: format!(
                            "port 22 at {host} stayed open: the Hub did not seem to restart. \
                             Is that the Hub's address?"
                        ),
                    })
                }
                SshWait::NotUp => {
                    return Err(Error::VerificationFailed {
                        message: format!(
                            "the Hub restarted but SSH did not answer at {host}: give it a \
                             minute more and try `ssh root@{host}`; if it stays closed, the \
                             stock system did not run the payload"
                        ),
                    })
                }
            }
        }
    }
    print_result(&rooted, json)
}

/// The private key to log in with: `--key`, or the newest harmony_owner key in ~/.ssh.
fn private_key(key: Option<&std::path::Path>) -> Result<std::path::PathBuf, Error> {
    if let Some(path) = key {
        return Ok(path.to_owned());
    }
    let owner = hng_core::owner_key::find(&hng_core::owner_key::ssh_dir()?)?;
    owner
        .map(|k| k.private_path)
        .ok_or_else(|| Error::PreconditionFailed {
            message: "no harmony_owner key in ~/.ssh: the Hub was rooted with another key; \
                      name its private key with --key"
                .to_owned(),
        })
}

fn known_hosts() -> Result<std::path::PathBuf, Error> {
    hng_core::hub_ssh::known_hosts_file().ok_or_else(|| Error::InvalidArguments {
        message: "no home folder for ~/.ssh/harmony_ng_known_hosts: set HARMONY_KNOWN_HOSTS"
            .to_owned(),
    })
}

/// `hng hub deploy`'s switches.
struct DeployChoices {
    start_fresh: bool,
    import_stock_setup: bool,
    no_backup: bool,
    kernel_check: bool,
}

fn hub_deploy(
    ip: &str,
    from: Option<&std::path::Path>,
    key: Option<&std::path::Path>,
    choices: DeployChoices,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::deploy::{self, Payload, Request, Stage, StockSetup};

    let host = hng_core::net::Host::parse(ip)?;
    let folder = from
        .map(std::path::Path::to_owned)
        .or_else(hng_core::hub::backup::harmony_folder)
        .ok_or_else(|| Error::PreconditionFailed {
            message: "the Harmony-NG folder was not found (from here or from hng's own folder): \
                      run from it, or name it with --from"
                .to_owned(),
        })?;
    let payload = Payload::in_folder(&folder);
    // before any connection: a folder without the programs is named at once
    let missing = payload.missing();
    if !missing.is_empty() {
        return Err(deploy::DeployError::Files {
            folder: payload.bin.clone(),
            layout: payload.layout,
            missing,
        }
        .into());
    }
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    let request = Request {
        backups: (!choices.no_backup).then(|| folder.join(hng_core::hub::backup::BACKUP_DIR)),
        stock_setup: if choices.start_fresh {
            StockSetup::StartFresh
        } else if choices.import_stock_setup {
            StockSetup::Import
        } else {
            StockSetup::Keep
        },
        kernel_check: choices.kernel_check,
        known_hosts: Some(known_hosts.clone()),
    };

    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = hng_core::hub_ssh::Session::connect(&host, &key, &known_hosts)?;
    let mut last = String::new();
    let mut progress = |stage: Stage| {
        let words = match stage {
            Stage::Checking => "Checking the Hub and the files".to_owned(),
            Stage::BackingUp { .. } => "Backing up the Hub's setup".to_owned(),
            Stage::Stopping => "Stopping the Hub's services".to_owned(),
            Stage::Sending { file, .. } => format!("Copying {file}"),
            Stage::Restarting => "Starting the services again".to_owned(),
        };
        if words != last {
            note(json, &words);
            last = words;
        }
    };
    let done = deploy::deploy(
        &mut session,
        &payload,
        &request,
        &mut std::thread::sleep,
        &mut progress,
    )?;
    print_result(&done, json)
}

fn hub_restore_setup(
    ip: &str,
    backup: Option<&std::path::Path>,
    dir: Option<&std::path::Path>,
    key: Option<&std::path::Path>,
    (network, other_hub): (bool, bool),
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::setup_restore::{self, Request, Stage};

    let host = hng_core::net::Host::parse(ip)?;
    let folder = hng_core::hub::backup::harmony_folder();
    let dir = dir
        .map(std::path::Path::to_owned)
        .or_else(|| {
            folder
                .as_ref()
                .map(|f| f.join(hng_core::hub::backup::BACKUP_DIR))
        })
        .unwrap_or_else(|| std::path::PathBuf::from(hng_core::hub::backup::BACKUP_DIR));
    if let Some(path) = backup {
        // a backup that cannot be put back is named before any connection
        setup_restore::setup_archive(path, network)?;
    }
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = hng_core::hub_ssh::Session::connect(&host, &key, &known_hosts)?;
    let backup = match backup {
        Some(path) => path.to_owned(),
        None => {
            let tag = hng_core::hub::config_backup::hub_tag(&mut session)?;
            setup_restore::setup_backups(&dir, Some(&tag))
                .into_iter()
                .next()
                .ok_or_else(|| Error::PreconditionFailed {
                    message: format!(
                        "no setup backup of this Hub ({tag}) in {}: name one with --backup",
                        dir.display()
                    ),
                })?
        }
    };
    note(json, &format!("Putting back {}", backup.display()));
    let request = Request {
        backup,
        dir,
        busybox: hng_core::hub::backup::find_stock_busybox(folder.as_deref()),
        network,
        other_hub,
    };
    let mut progress = |stage: Stage| {
        note(
            json,
            match stage {
                Stage::Checking => "Checking the backup and the Hub",
                Stage::BackingUp => "Backing up the Hub's current setup",
                Stage::Sending => "Copying the setup to the Hub",
                Stage::Restoring => "Stopping Harmony-NG and putting the setup back",
                Stage::Starting => "Starting Harmony-NG again",
            },
        );
    };
    let done = setup_restore::restore(
        &mut session,
        &request,
        &mut std::thread::sleep,
        &mut progress,
    )?;
    print_result(&done, json)
}

/// `hng hub system`; `print`: show the result (`hng hub update` goes on to the deploy). Returns
/// whether the Hub was changed.
fn hub_system(
    ip: &str,
    files: Option<&std::path::Path>,
    dir: Option<&std::path::Path>,
    key: Option<&std::path::Path>,
    (force, yes): (bool, bool),
    json: bool,
) -> Result<bool, Error> {
    run_system(ip, files, dir, key, (force, yes, false), json, true)
}

fn run_system(
    ip: &str,
    files: Option<&std::path::Path>,
    dir: Option<&std::path::Path>,
    key: Option<&std::path::Path>,
    (force, yes, use_icon_space): (bool, bool, bool),
    json: bool,
    print: bool,
) -> Result<bool, Error> {
    use hng_core::hub::system::{self, Files, Installed, Plan, Stage};
    use hng_core::hub_ssh::{Remote, Session};

    let host = hng_core::net::Host::parse(ip)?;
    let folder = hng_core::hub::backup::harmony_folder();
    let files = match (files, folder.as_deref()) {
        (Some(files), folder) => Files::in_dir(files, folder),
        (None, Some(folder)) => Files::in_folder(folder),
        (None, None) => {
            return Err(Error::PreconditionFailed {
                message: "the Harmony-NG folder was not found (from here or from hng's own \
                          folder): run from it, or name the system's files with --files"
                    .to_owned(),
            })
        }
    };
    let images = files.load()?;
    let backups = dir.map(std::path::Path::to_owned).unwrap_or_else(|| {
        folder
            .as_deref()
            .unwrap_or(std::path::Path::new("."))
            .join(hng_core::hub::backup::BACKUP_DIR)
    });
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;

    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = Session::connect(&host, &key, &known_hosts)?;
    let mut last = String::new();
    let mut progress = |stage: Stage| {
        let words = match stage {
            Stage::Checking => "Checking the Hub".to_owned(),
            Stage::BackingUp { part, .. } => format!("Backing up the {part} partition"),
            Stage::MakingRoom => "Stopping services, making room".to_owned(),
            Stage::Sending { what, sent, total } => {
                format!("Copying {what}: {}%", sent * 100 / total.max(1) / 25 * 25)
            }
            Stage::WritingKernel => "Writing the 6.18 kernel (do not cut the power)".to_owned(),
            Stage::Restarting => "Restarting the Hub".to_owned(),
            Stage::WaitingForHub => {
                "Waiting for the Hub to start its new system (a few minutes)".to_owned()
            }
        };
        if words != last {
            note(json, &words);
            last = words;
        }
    };
    let request = system::Request {
        backups,
        force,
        stock_root: None,
    };
    let mut asked: Option<Plan> = None;
    let icons = if use_icon_space && yes {
        let unit =
            hng_core::hub::unit_id::UnitId::from_session(&mut session)?.ok_or_else(|| {
                Error::PreconditionFailed {
                    message: "Cannot verify Hub identity".into(),
                }
            })?;
        Some(hng_core::hub::update_icons::Reserve::new(
            unit,
            &request.backups,
        ))
    } else {
        None
    };
    let installed = if let Some(save) = &icons {
        save.update(&mut session, &images, &request, &mut progress)?
    } else {
        system::install(
            &mut session,
            &images,
            &request,
            &mut |plan| {
                asked = Some(plan);
                yes
            },
            &mut progress,
        )?
    };
    let reconnect =
        || Session::connect(&host, &key, &known_hosts).map(|s| Box::new(s) as Box<dyn Remote>);
    match installed {
        Installed::Declined { .. } => {
            let plan = asked.unwrap_or(Plan::Update {
                kernel: false,
                root: false,
            });
            let what = match plan {
                Plan::Switch => "switch the Hub to the Linux 6.18 system".to_owned(),
                Plan::OneDataPartition => "move the Hub to one data partition".to_owned(),
                Plan::Update { kernel, root } => format!(
                    "write the Hub's {}",
                    match (kernel, root) {
                        (true, true) => "kernel and root file system",
                        (true, false) => "kernel",
                        _ => "root file system",
                    }
                ),
            };
            Err(Error::InvalidArguments {
                message: format!(
                    "this would {what} and restart it. {} Run again with --yes to go ahead",
                    plan.warning()
                ),
            })
        }
        Installed::Updated(updated) if !updated.restarts => {
            if print {
                print_result(&Installed::Updated(updated), json)?;
            } else {
                note(json, "The Hub's system is this release's already");
            }
            Ok(false)
        }
        Installed::Updated(updated) => {
            drop(session);
            let (mut back, _) =
                system::wait_back(&mut { reconnect }, &mut std::thread::sleep, &mut progress)?;
            if let Some(save) = &icons {
                save.verify(back.as_mut())?;
            }
            let done = system::finish_update(back.as_mut(), &images, updated, &mut progress);
            if let Some(save) = &icons {
                note(json, "Checking and restoring saved icons");
                save.restore(back.as_mut())?;
            }
            if print {
                print_result(&done, json)?;
            }
            Ok(true)
        }
        Installed::Switched(switched) => {
            drop(session);
            let (mut back, kernel) =
                system::wait_back(&mut { reconnect }, &mut std::thread::sleep, &mut progress)?;
            let done = system::finish(back.as_mut(), &images, switched, kernel, &mut progress);
            if print {
                print_result(&done, json)?;
            }
            Ok(true)
        }
    }
}

/// `hng hub update`: the setup backed up, the system updated where it differs, the deploy.
fn hub_update(
    ip: &str,
    key: Option<&std::path::Path>,
    yes: bool,
    use_icon_space: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::config_backup;
    use hng_core::hub::system::{self, Mode};
    use hng_core::hub_ssh::Remote;

    // an update is for a Hub on Harmony-NG's system: `hng hub system` switches the others
    {
        let host = hng_core::net::Host::parse(ip)?;
        let mut session =
            hng_core::hub_ssh::Session::connect(&host, &private_key(key)?, &known_hosts()?)?;
        let ask = |session: &mut hng_core::hub_ssh::Session, command: &str| {
            session
                .exec(command, b"", std::time::Duration::from_secs(30))
                .map(|o| o.stdout_text())
        };
        let kernel = ask(&mut session, "uname -r")?;
        let mtd = ask(&mut session, "cat /proc/mtd")?;
        match system::detect_mode(&kernel, &mtd)? {
            Mode::Current => {}
            Mode::Stock => {
                return Err(Error::PreconditionFailed {
                    message: "the Hub runs the stock firmware: there is no Harmony-NG to update \
                              (install it with `hng hub system` and `hng hub deploy`)"
                        .to_owned(),
                })
            }
            Mode::OldLayout => {
                return Err(Error::PreconditionFailed {
                    message: "the Hub has the old flash layout: move it to one data partition \
                              with `hng hub system` first"
                        .to_owned(),
                })
            }
        }
    }
    if !yes {
        // says what the system update would write (an error), or that it writes nothing
        run_system(ip, None, None, key, (false, false, false), json, false)?;
        return Err(Error::InvalidArguments {
            message: "the Hub's system is this release's already; this would back up its setup \
                      and bring Harmony-NG to the release (only the files that differ). Run \
                      again with --yes to go ahead"
                .to_owned(),
        });
    }
    {
        let host = hng_core::net::Host::parse(ip)?;
        let folder =
            hng_core::hub::backup::harmony_folder().ok_or_else(|| Error::PreconditionFailed {
                message:
                    "the Harmony-NG folder was not found (from here or from hng's own folder): \
                      run from it"
                        .to_owned(),
            })?;
        let key_path = private_key(key)?;
        let known_hosts = known_hosts()?;
        note(json, "Backing up the Hub's setup");
        let mut session = hng_core::hub_ssh::Session::connect(&host, &key_path, &known_hosts)?;
        let saved = config_backup::back_up(
            &mut session,
            &config_backup::Request {
                dir: folder.join(hng_core::hub::backup::BACKUP_DIR),
                busybox: hng_core::hub::backup::find_stock_busybox(Some(&folder)),
            },
            &mut |_| {},
        )?;
        note(json, &format!("Saved {}", saved.rolling.display()));
    }
    run_system(
        ip,
        None,
        None,
        key,
        (false, true, use_icon_space),
        json,
        false,
    )?;
    hub_deploy(
        ip,
        None,
        key,
        DeployChoices {
            start_fresh: false,
            import_stock_setup: false,
            // backed up above
            no_backup: true,
            kernel_check: true,
        },
        json,
    )
}

fn hub_rollback(
    ip: &str,
    backup: Option<&std::path::Path>,
    factory_fresh: bool,
    key: Option<&std::path::Path>,
    yes: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::rollback::{self, RollbackRequest, Stage};
    use hng_core::hub_ssh::{Remote, Session};

    let host = hng_core::net::Host::parse(ip)?;
    let folder =
        hng_core::hub::backup::harmony_folder().ok_or_else(|| Error::PreconditionFailed {
            message:
                "the Harmony-NG folder was not found (from here or from hng's own folder): run \
                  from it (its kernel6/static/hub_util writes the partitions)"
                    .to_owned(),
        })?;
    let backups = folder.join(hng_core::hub::backup::BACKUP_DIR);
    let backup = match backup {
        Some(dir) => dir.to_owned(),
        None => rollback::switch_backups(&backups, host.as_str())
            .into_iter()
            .next()
            .map(|b| b.dir)
            .ok_or_else(|| Error::PreconditionFailed {
                message: format!(
                    "no complete switch backup of {} in {}: name one with --backup",
                    host.as_str(),
                    backups.display()
                ),
            })?,
    };
    let request = RollbackRequest::new(&backup, &folder, factory_fresh);
    let images = request.load()?;
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = Session::connect(&host, &key, &known_hosts)?;
    let mut last = String::new();
    let mut progress = |stage: Stage| {
        let words = match stage {
            Stage::Checking => "Checking the Hub".to_owned(),
            Stage::Sending { what, sent, total } => {
                format!("Copying {what}: {}%", sent * 100 / total.max(1) / 25 * 25)
            }
            Stage::Verifying => "Checking the images on the Hub".to_owned(),
            Stage::Writing => "Writing the partitions (do not cut the power)".to_owned(),
            Stage::WaitingForHub => "Waiting for the write (about 15 minutes)".to_owned(),
            Stage::StillWriting(line) => format!("Still writing: {line}"),
            Stage::Restarting(line) => format!("Written, the Hub restarts: {line}"),
        };
        if words != last {
            note(json, &words);
            last = words;
        }
    };
    let kernel = rollback::check_hub(&mut session, &mut progress)?;
    if !yes {
        return Err(Error::InvalidArguments {
            message: format!(
                "the Hub runs {kernel}; this would write back the partitions of {} (what \
                 changed since the switch is lost) and restart it on the stock firmware. Keep \
                 its power on until then. Run again with --yes to go ahead",
                backup.display()
            ),
        });
    }
    let started = rollback::start(&mut session, &images, &mut progress)?;
    drop(session);
    let done = rollback::wait_restored(
        &mut || Session::connect(&host, &key, &known_hosts).map(|s| Box::new(s) as Box<dyn Remote>),
        started,
        &mut std::thread::sleep,
        &std::time::Instant::now,
        &mut progress,
    )?;
    print_result(&done, json)
}

fn hub_restore_stock(
    ip: &str,
    backup: Option<&std::path::Path>,
    stock_resources: Option<&std::path::Path>,
    pure_stock: bool,
    key: Option<&std::path::Path>,
    yes: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::restore_stock::{self, Request, Stage};

    let host = hng_core::net::Host::parse(ip)?;
    let folder = hng_core::hub::backup::harmony_folder();
    let backups = folder
        .as_deref()
        .unwrap_or(std::path::Path::new("."))
        .join(hng_core::hub::backup::BACKUP_DIR);
    let backup = match backup {
        Some(path) => path.to_owned(),
        None => restore_stock::default_backup(&backups, Some(host.as_str())).ok_or_else(|| {
            Error::PreconditionFailed {
                message: format!(
                    "no stock backup in {}: name one with --backup",
                    backups.display()
                ),
            }
        })?,
    };
    let checked = restore_stock::check(Request {
        backup,
        pure_stock,
        stock_resources: stock_resources.map(std::path::Path::to_owned),
        backups_dir: backups,
        busybox: hng_core::hub::backup::find_stock_busybox(folder.as_deref()),
    })?;
    if !yes {
        return Err(Error::InvalidArguments {
            message: format!(
                "{} checks out ({} entries); this would replace the Hub's /cache and /data with \
                 it and restart it on the stock firmware. Run again with --yes to go ahead",
                checked.request.backup.display(),
                checked.entries
            ),
        });
    }
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = hng_core::hub_ssh::Session::connect(&host, &key, &known_hosts)?;
    let mut last = String::new();
    let done = restore_stock::restore_stock(&mut session, &checked, &mut |stage| {
        let words = match stage {
            Stage::Checking => "Checking the Hub".to_owned(),
            Stage::Stopping => "Stopping its programs".to_owned(),
            Stage::Busybox => "Getting BusyBox ready for the copy".to_owned(),
            Stage::Extracting {
                stock_files,
                sent,
                total,
            } => format!(
                "Writing {}: {}%",
                if stock_files {
                    "the stock files"
                } else {
                    "the backup"
                },
                sent * 100 / total.max(1) / 25 * 25
            ),
            Stage::Syncing => "Flushing the flash".to_owned(),
            Stage::Restarting => "Restarting the Hub".to_owned(),
        };
        if words != last {
            note(json, &words);
            last = words;
        }
    })?;
    print_result(&done, json)
}

fn hub_backup(
    ip: &str,
    dir: Option<&std::path::Path>,
    key: Option<&std::path::Path>,
    busybox: Option<&std::path::Path>,
    update_latest: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::backup::{self, Stage};

    let host = hng_core::net::Host::parse(ip)?;
    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    let folder = backup::harmony_folder();
    let request = backup::Request {
        dir: dir.map(std::path::Path::to_owned).unwrap_or_else(|| {
            folder
                .as_deref()
                .unwrap_or(std::path::Path::new("."))
                .join(backup::BACKUP_DIR)
        }),
        busybox: busybox
            .map(std::path::Path::to_owned)
            .or_else(|| backup::find_stock_busybox(folder.as_deref())),
        keep_latest: !update_latest,
    };

    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = hng_core::hub_ssh::Session::connect(&host, &key, &known_hosts)?;
    let mut last_mb = None;
    let taken = backup::backup_stock(&mut session, &request, &mut |stage| match stage {
        Stage::Checking => note(json, "Checking that the Hub is stock"),
        Stage::StagingBusybox { bytes } => note(
            json,
            &format!("Staging BusyBox ({bytes} bytes) to /tmp/busybox"),
        ),
        Stage::Copying { bytes } => {
            let mb = bytes / (4 * 1024 * 1024) * 4;
            if last_mb != Some(mb) {
                last_mb = Some(mb);
                note(json, &format!("Copying /cache and /data: {mb} MB"));
            }
        }
        Stage::Verifying => note(json, "Reading the archive back"),
    })?;
    print_result(&taken, json)
}

/// Progress on stderr, in text mode only: stdout carries only the result.
fn note(json: bool, line: &str) {
    if !json {
        let _ = writeln!(io::stderr().lock(), "{line}...");
    }
}

fn hub_reset_auth(
    ip: &str,
    key: Option<&std::path::Path>,
    disable: bool,
    username: Option<&str>,
    password_stdin: bool,
    json: bool,
) -> Result<(), Error> {
    use hng_core::hub::reset_auth::{self, ResetAction};

    let host = hng_core::net::Host::parse(ip)?;
    let action = if disable {
        ResetAction::DisableAuth
    } else {
        let user = username.unwrap_or("admin").trim().to_owned();
        if !hng_core::hub::account::valid_username(&user) {
            return Err(Error::InvalidArguments {
                message: "Usernames use 1 to 63 letters, digits, '.', '_', '@', '+' or '-'."
                    .to_owned(),
            });
        }
        let password = if password_stdin {
            let mut line = String::new();
            io::stdin().read_line(&mut line).map_err(Error::Io)?;
            line.trim_end_matches(['\r', '\n']).to_owned()
        } else if io::stdin().is_terminal() {
            rpassword::prompt_password(format!("New password for '{user}': ")).map_err(|error| {
                Error::InvalidArguments {
                    message: format!(
                        "cannot ask the password ({error}): pass --password-stdin or --disable"
                    ),
                }
            })?
        } else {
            return Err(Error::InvalidArguments {
                message: "pass --password-stdin to read the password from standard input, or --disable to turn sign-in off".to_owned(),
            });
        };
        let action = ResetAction::set_admin(user, password);
        reset_auth::validate(&action)?;
        action
    };

    let key = private_key(key)?;
    let known_hosts = known_hosts()?;
    note(json, &format!("Connecting to {}", host.as_str()));
    let mut session = hng_core::hub_ssh::Session::connect(&host, &key, &known_hosts)?;
    let report = reset_auth::reset_auth(&mut session, &action)?;
    print_result(&report, json)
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
