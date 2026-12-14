//! Non-interactive read-only guard for the owner Setup maintenance workflow.
//! The account library verifies a single matching Setup grant and keeps it private.
use hng_core::hub::{
    account::{self, App, Target},
    unit_id::UnitId,
};
use std::{env, path::Path, process::ExitCode};

fn verify() -> Result<(), &'static str> {
    let args: Vec<String> = env::args().collect();
    let [_, address, backup, version] = args.as_slice() else {
        return Err(
            "Expected a local Hub address, partition backup directory and expected version.",
        );
    };
    let unit = UnitId::from_backup(Path::new(backup)).ok_or("Invalid recovery backup.")?;
    let target = Target::select(address, None).map_err(|_| "Discovery failed.")?;
    if !unit.matches_account(&target) {
        return Err("Hub identity mismatch.");
    }
    account::desktop(App::Setup)
        .verify_setup_update(&target, version, (version == "4.0.3").then_some("18f4728"))
        .map_err(|_| "Cannot verify remembered admin access, firmware version and idle state.")
}

fn main() -> ExitCode {
    match verify() {
        Ok(()) => {
            println!("verified");
            ExitCode::SUCCESS
        }
        Err(message) => {
            eprintln!("{message}");
            ExitCode::FAILURE
        }
    }
}
