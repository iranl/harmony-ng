/**
 * The installer's own texts, in English (the reference). Shared words (Cancel, Retry, Close, the
 * password toggle) come from the web app's catalogue; see ../index.svelte.ts.
 */

const en = {
  start: {
    title: 'Install Harmony-NG on a Hub',
    intro:
      'Harmony-NG replaces the software of a Logitech Harmony Hub. The original firmware is saved and checked before Harmony-NG is installed.',
    needs: 'What you need',
    need_link: 'A USB data cable, or the Hub on the same network as this computer',
    need_wifi: 'The name and password of the Wi-Fi network the Hub should join',
    need_power: 'The Hub plugged in for the whole install',
    python: 'Python {version} on this computer',
    script: 'Installer: {path}',
    script_missing:
      'install_hub.py was not found next to this app. Choose it in the tools folder of the Harmony-NG release.',
    choose_script: 'Choose install_hub.py',
    picked:
      'This file runs as a program on this computer: choose it only from a Harmony-NG release.',
    python_missing:
      'Python 3.13 or newer is needed and was not found. Install it from python.org, then open this app again.',
    python_too_old:
      'Python {version} is too old. Install Python 3.13 or newer from python.org, then open this app again.',
    begin: 'Start',
    fresh: 'Second-hand Hub: start with no devices or activities',
    fresh_hint:
      'Leaves the previous owner’s Logitech setup out of Harmony-NG. Choose it before the first install: it cannot be undone from this app.',
    stopped: 'The install was stopped.',
  },
  steps: {
    label: 'Install steps',
    detect: 'Find the Hub',
    wifi: 'Wi-Fi',
    root: 'Open the Hub',
    backup: 'Back up the original firmware',
    deploy: 'Install Harmony-NG',
    kernel6: 'Linux 6.18 system',
    verify: 'Check the Hub',
  },
  status: {
    waiting: 'Waiting',
    running: 'In progress',
    percent: '{percent}%',
    done: 'Done',
    skipped: 'Skipped',
    failed: 'Failed',
  },
  run: {
    title: 'Installing Harmony-NG',
    writing: 'The Hub is being written: keep it plugged in.',
    stopping:
      'Stopping. The running step is given up to a minute to clean up; writing the Linux 6.18 system is never cut short.',
    stopping_quit:
      'Stopping, then the app closes. The running step is given up to a minute to clean up; writing the Linux 6.18 system is never cut short.',
    stopping_kill:
      'Stopping. On Windows the running step is ended at once, without cleaning up; writing the Linux 6.18 system is never cut short.',
    stopping_quit_kill:
      'Stopping, then the app closes. On Windows the running step is ended at once, without cleaning up; writing the Linux 6.18 system is never cut short.',
  },
  prompt: {
    submit: 'Continue',
    yes: 'Yes',
    no: 'No',
    choose: 'Choose an option.',
  },
  stop: {
    title: 'Stop the install?',
    message:
      'The Hub is being written. Stopping now can leave it half installed: start again to finish. The backup of the original firmware is kept.',
    message_kill:
      'The Hub is being written. On Windows, stopping ends the running step at once, without cleaning up: the Hub can be left half installed, with Harmony-NG not running, until you start again. Writing the Linux 6.18 system is never cut short. The backup of the original firmware is kept.',
    confirm: 'Stop',
    keep: 'Keep installing',
  },
  done: {
    title: 'Harmony-NG is installed',
    address: 'Hub address',
    open_web_ui: 'Open the web UI',
    backup: 'Backup of the original firmware',
    backup_hint: 'Keep it: it puts the original firmware back on the Hub.',
    remote_hint:
      'Harmony-NG also runs on the Harmony screen remotes: install one now, or later from the start screen.',
  },
  remote: {
    open: 'Install a remote',
    title: 'Install Harmony-NG on a remote',
    intro:
      'For the Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home and Touch. Each step opens in a terminal window, where it asks its questions and shows its progress.',
    before: 'Before you start',
    unplug_hub: 'Unplug the Hub’s USB cable from this computer',
    plug_remote:
      'Plug in the remote with a USB data cable, on its bottom port (not the charging cradle)',
    steps: 'Steps',
    root: 'Open the remote',
    root_hint: 'Once per remote: gives this computer access to it and saves its original files.',
    kernel6: 'Linux 6.18 system',
    kernel6_hint:
      'Once per remote, after opening it: about 20 minutes with its backup. The Harmony-NG interface runs on it.',
    deploy: 'Install Harmony-NG',
    deploy_hint: 'Installs the interface of the remote. Run it again to update it.',
    run: 'Run',
    run_step: 'Run: {step}',
    next_remote: 'Another remote: unplug this one, plug in the next and run the steps again.',
    opened: '{step} runs in a terminal window: answer its questions there.',
    manual: 'No terminal window could be opened. Run these commands in a terminal:',
    manual_detail: 'The terminal said: {detail}',
    command: 'Commands to run',
    close_terminal: 'The step has ended. Press Enter to close this window.',
    guide: 'Remote guide',
  },
  failed: {
    title: 'The install stopped',
    step: 'At the step {step}',
    retry_hint: 'Retry runs the install again.',
    invalid_line: 'The installer sent a line this app cannot read.',
    unsupported_version:
      'This installer is newer than this app. Use the app from the same Harmony-NG release.',
    no_result: 'The installer stopped without saying how the install ended.',
  },
  hub: {
    address: 'Hub address for the next run: {address}',
    resume: 'If the Hub answers at this address, the steps it already has are skipped.',
    forget: 'Forget this address',
  },
  log: {
    title: 'Debug log',
    filter: 'Show',
    filter_debug: 'Debug',
    filter_info: 'Info',
    filter_warn: 'Warnings',
    filter_error: 'Errors',
    level_debug: 'Debug',
    level_info: 'Info',
    level_warn: 'Warning',
    level_error: 'Error',
    copy: 'Copy',
    copied: 'Lines copied',
    copy_failed: 'The lines could not be copied.',
    export: 'Export log',
    file: 'harmony-ng-install.log',
    saved: 'Log saved to {path}',
    save_failed: 'The log could not be saved: {error}',
    empty: 'No lines yet.',
    shown: 'Entries shown: {shown} of {total}',
  },
  errors: {
    python_missing: 'Python 3.13 or newer was not found.',
    python_too_old: 'Python {version} is too old: the installer needs 3.13 or newer.',
    script_missing: '{path} could not be found.',
    busy: 'An install is already running.',
    spawn: 'The installer could not start: {detail}',
    unknown: 'Something went wrong: {detail}',
  },
};

type Widen<T> = T extends string ? string : { [K in keyof T]: Widen<T[K]> };

/** The shape every catalogue of the installer must match; derived from English. */
export type InstallerCatalog = Widen<typeof en>;

type Leaves<T> = {
  [K in keyof T & string]: T[K] extends string ? K : `${K}.${Leaves<T[K]>}`;
}[keyof T & string];

/** Every dotted key of the installer's catalogue, e.g. `start.title`. */
export type InstallerKey = Leaves<typeof en>;

export default en;
