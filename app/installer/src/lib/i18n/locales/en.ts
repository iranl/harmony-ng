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
    network: 'Hubs on your network',
    searching: 'Looking for Hubs on your network…',
    none_found: 'No Hub answered on your network.',
    search_again: 'Search again',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Original firmware · {address}',
    hub_stock_version: 'Original firmware {version} · {address}',
    update: 'Update over the network',
    update_hub: 'Update {name} over the network',
    install: 'Install',
    install_hub: 'Install Harmony-NG on {name}',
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
      'After opening the remote, and again with each new Harmony-NG release: about 20 minutes with its backup. The Harmony-NG interface runs on it.',
    deploy: 'Install Harmony-NG',
    deploy_hint:
      'Installs the interface of the remote. Run it again with each new release, after the Linux 6.18 system.',
    run: 'Run',
    run_step: 'Run: {step}',
    next_remote: 'Another remote: unplug this one, plug in the next and run the steps again.',
    no_answer:
      'A remote set up with an older release may not answer once plugged back in: restart it with the USB cable plugged in, then run the step again.',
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
  // install_hub.py's texts, by its message keys (docs/INSTALL_HUB_EVENTS.md, Translated texts).
  script: {
    detect: {
      looking: 'Looking for the Hub',
      ssh_system: 'The Hub at {ip} answers over SSH (Linux 6.18 system)',
      ssh_ng3: 'The Hub at {ip} answers over SSH (original kernel, Harmony-NG 3.x)',
      ssh_rooted: 'The Hub at {ip} answers over SSH (original firmware, already open)',
      lan: 'Hub on the network at {ip} (not open yet)',
      usb: 'Hub on USB',
      usb_ng: 'Hub on USB with Harmony-NG; root does not log in over SSH at {ip} yet',
      searching: 'Looking for Hubs on the network',
    },
    wifi: {
      rooted: 'The Hub is already open',
      on_network: 'The Hub is already on the network',
      harmony_ng: 'Harmony-NG already runs on the Hub',
      settings: 'Wi-Fi settings',
      kept: 'The Hub keeps its Wi-Fi (the next step checks that it is connected)',
      set: 'The next step sends the settings for “{ssid}” over USB',
    },
    root: {
      ssh_works: 'Root access over SSH already works',
      rooting: 'Opening the Hub (SSH access, backup of the original firmware)',
      usb_key: 'Installing your SSH key over USB',
      done: 'Root access over SSH works at {ip}',
    },
    backup: {
      ng3: 'The Hub no longer runs the original firmware: Harmony-NG is installed',
      system: 'The Hub no longer runs the original firmware: it runs the Linux 6.18 system',
      earlier: 'Taken before: {path}',
      saving: 'Backing up /cache and /data',
      saved: 'Saved and checked: {path}',
    },
    kernel6: {
      kept: 'The Hub keeps its Linux 6.18 system',
      switching: 'Switching to the Linux 6.18 system',
      updating: 'Updating the Linux 6.18 system',
      unchanged: 'The Hub already has this kernel and root file system',
      done: 'The Hub runs the Linux 6.18 system',
    },
    deploy: {
      deploying: 'Installing Harmony-NG',
      done: 'Harmony-NG installed',
    },
    verify: {
      checking: 'Checking the services and the web UI',
      done: 'The services run and the web UI answers',
    },
    prompt: {
      host_key:
        'The SSH host key of {ip} changed (Hub opened again, reset or replaced?). Forget the old key and trust the new one?',
      hub_ip: 'The Hub’s IP address on your network',
      method: 'How is the Hub connected?',
      method_usb: 'USB cable (Harmony Hub)',
      method_lan: 'Network only (Harmony Pro 2400, or a Hub that USB does not see)',
      wifi_setup: 'Set the Hub’s Wi-Fi now? (No: it is already on your 2.4 GHz network)',
      wifi_ssid: 'Wi-Fi network name (2.4 GHz)',
      wifi_ssid_empty: 'The network name cannot be empty. Wi-Fi network name (2.4 GHz)',
      wifi_password: 'Wi-Fi password for “{ssid}”',
      root_wifi_ssid: 'Wi-Fi network name (2.4 GHz)',
      root_wifi_password: 'Wi-Fi password for “{ssid}”',
      battery:
        'Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the kernel is written can brick it.',
      battery_stock:
        'Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the kernel is written can brick it. Everything in /cache goes (the Linux 6.18 system makes a new one; the install then puts Harmony-NG’s files back).',
      battery_old_layout:
        'Is the Hub powered from a battery-backed source (power bank, laptop)? A power cut while the kernel is written can brick it. Everything in /cache except the boot flags goes (the install then puts Harmony-NG’s files back).',
      firmware_update:
        'The Hub’s firmware is not the latest. Download and install the latest official firmware ({version}) first?',
      icons:
        '{file} was not found. Build it now (about 1,350 device and activity icons, from a remote backup on this computer when there is one, else from Logitech’s remote firmware)?',
      fallback_wifi_ssid: 'Fallback Wi-Fi network name (leave it empty to skip, for Ethernet only)',
      fallback_wifi_password: 'Fallback Wi-Fi password (empty for an open network)',
      method_update: 'Update {name} at {address} over the network (Harmony-NG)',
      method_install: 'Install on {name} at {address} (original firmware)',
    },
    error: {
      host_key_changed: 'The SSH host key of {ip} changed.',
      unknown_kernel: '{ip} runs kernel {release}: not a Harmony Hub.',
      no_address: 'No Hub address was given.',
      root_failed: 'Opening the Hub stopped (exit status {status}); see the debug log.',
      no_ssh: 'The Hub was opened, but root does not log in over SSH at {ip}.',
      no_ssh_usb_key:
        'The SSH key was installed over USB, but root does not log in over SSH at {ip}.',
      usb_network:
        'The Hub on USB runs Harmony-NG, but SSH answers neither on its USB network ({ip}) nor over Wi-Fi.',
      ssh_key: 'No SSH key to install over USB: {error}',
      usb_key_failed: 'The Hub took no SSH key over USB (exit status {status}); see the debug log.',
      backup_failed:
        'No checked backup of the original firmware: nothing more is written to the Hub.',
      kernel6_required:
        'This Harmony-NG needs the Linux 6.18 system; the Hub runs the original kernel.',
      kernel6_failed:
        'Writing the Linux 6.18 system stopped (exit status {status}); see the debug log.',
      deploy_missing: 'deploy_hub.py was not found next to the installer.',
      deploy_failed: 'Installing Harmony-NG stopped (exit status {status}); see the debug log.',
      verify_ssh: 'SSH to {ip} failed: the services could not be checked.',
      verify_daemon: 'hub_daemon is not running on the Hub.',
      verify_web: 'The web UI does not answer on {ip}:{port}.',
      internal: 'Unexpected error: {error}',
      no_ssh_client: 'The OpenSSH client was not found ({missing}).',
      known_hosts: 'SSH’s known_hosts file cannot be used: {problem}',
      cancelled: 'Cancelled: nothing more was done.',
      cancelled_stop: 'Cancelled: {stop}.',
      interrupted: 'Interrupted.',
      interrupted_stop: 'Interrupted: {stop}.',
      interrupted_step: 'Interrupted',
      ng_no_ssh:
        '{name} at {ip} runs Harmony-NG, but root does not log in over SSH from this computer.',
    },
    hint: {
      host_key_changed:
        'Check that {ip} is your Hub, then run the install again and accept the new key.',
      check_address: 'Check the Hub’s address.',
      enter_address: 'Enter the Hub’s address.',
      root_failed: 'Fix the cause the debug log names, then run the install again.',
      no_ssh: 'Check that {ip} is the Hub’s address, then run the install again.',
      usb_network:
        'Unplug the USB cable, plug it in again and wait a minute: this computer must set up a network adapter for the Hub (address 192.168.7.2). Then run the install again.',
      ssh_key: 'Fix the key it names, then run the install again.',
      usb_key_failed:
        'When the debug log says the Hub has a key already, or the Hub runs Harmony-NG 3.x (which takes no key over USB), copy the key the Hub was opened with (the harmony_owner_ files in the .ssh folder of the computer that opened it) to this computer’s .ssh folder, then run the install again.',
      backup_failed: 'Fix the cause the debug log names, then run the install again.',
      kernel6_required: 'Run the install again with the Linux 6.18 system.',
      deploy_missing: 'Use the installer of a complete release bundle.',
      verify_ssh: 'Wait for the Hub to come back, then open the web UI in a browser.',
      verify_daemon: 'Check /tmp/harmony-init.log on the Hub.',
      verify_web: 'Wait a minute and open it in a browser; check /tmp/harmony-init.log on the Hub.',
      kernel_write:
        'Read the last lines of the debug log: when they say the kernel write failed, do not restart the Hub and run the install again at once.',
      resume: 'Run the install again: it checks the Hub and skips the steps already done.',
      run_again: 'Run the install again.',
      no_ssh_client:
        'Install the OpenSSH client (Windows: Settings > Optional features > OpenSSH Client), then run the install again.',
      known_hosts: 'Fix the owner of the file it names.',
      ng_no_ssh:
        'Run the install on the computer that installed Harmony-NG on this Hub: it has the Hub’s SSH key. If the Hub has just restarted, wait a minute and try again.',
    },
    stop: {
      killed: '{tool} was ended in the middle of its step',
      killed_restarted:
        '{tool} was ended in the middle of its step; the Hub’s services were started again',
      killed_not_restarted:
        '{tool} was ended in the middle of its step; the Hub’s services could not be started again: run /data/harmony/init.sh start on {ip}',
      ended: '{tool} was stopped in the middle of its step and ended it',
      timeout:
        '{tool} did not end its step within {seconds} s and was ended: the Hub may be half installed',
      killed_half: '{tool} was ended in the middle of its step: the Hub may be half installed',
    },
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
