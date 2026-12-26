/**
 * The installer's own texts, in English (the reference). Shared words (Cancel, Retry, Close, the
 * password toggle) come from the web app's catalogue; see ../index.svelte.ts.
 */

const en = {
  start: {
    repair: 'A Hub that no longer starts',
    repair_hint:
      'A Hub with USB recovery (U-Boot-NG): write its system again, over USB or, for a Hub Pro 2400, over the network.',
    title: 'What do you want to install?',
    intro:
      'Harmony-NG replaces the software of the Logitech Harmony Hub and of its screen remotes. The original files are saved and checked before Harmony-NG is installed.',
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
    uboot_ng: 'Also install USB recovery (U-Boot-NG)',
    uboot_ng_hint:
      'Adds a boot loader that lets a Hub that no longer starts be repaired over USB, with no serial cable. Harmony Hub only, not the Pro 2400. Optional: the Hub runs the same without it. With it, the Pair button held at power-on starts USB recovery instead of the factory reset.',
    stopped: 'The install was stopped.',
    network: 'Hubs on your network',
    searching: 'Looking for Hubs on your network…',
    none_found: 'No Hub answered on your network.',
    search_again: 'Search again',
    address: 'Hub not in the list? Its IP address',
    address_hint: 'For a Hub on another network or VLAN, which the search does not reach.',
    address_use: 'Use this address',
    address_invalid: 'Enter an IP address such as 192.168.1.20, or a host name.',
    hub_ng: 'Harmony-NG · {address}',
    hub_ng_version: 'Harmony-NG {version} · {address}',
    hub_stock: 'Original firmware · {address}',
    hub_stock_version: 'Original firmware {version} · {address}',
    update: 'Update over the network',
    update_hub: 'Update {name} over the network',
    install: 'Install',
    install_hub: 'Install Harmony-NG on {name}',
    usb: 'A Hub over USB',
    remote: 'A remote',
    remote_hint:
      'A Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home or Touch, also for a Hub installed before',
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
  steps_remote: {
    detect: 'Find the remote',
    root: 'Open the remote',
    backup: 'Back up the original files',
    kernel6: 'Linux 6.18 system',
    deploy: 'Install the remote interface',
    verify: 'Check the remote',
    network: 'USB network',
  },
  status: {
    waiting: 'Waiting',
    running: 'In progress',
    percent: '{percent}%',
    done: 'Done',
    skipped: 'Skipped',
    failed: 'Failed',
  },
  progress: {
    amount: '{done} of {total}',
    stalled: 'no data for {time}',
    left: 'about {time} left',
    left_soon: 'less than a minute left',
    waited: '{elapsed} of at most {limit}',
  },
  run: {
    title_recovery: 'Repairing the Hub',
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
    writing_remote: 'The remote is being written: keep it on its USB cable.',
    uncut:
      'The Linux 6.18 system is being written: keep the Hub plugged in. This part is never cut short.',
    uncut_remote:
      'The Linux 6.18 system is being written: keep the remote on its USB cable. This part is never cut short.',
    stopping_uncut:
      'Stopping once the Linux 6.18 system is written: keep the device plugged in until then.',
    slow_link:
      'The USB link is slow ({rate} KB/s): a backup can take an hour. Plug the cable into a port of the computer itself, not a hub, dock or monitor, or try another data cable.',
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
    message_remote:
      'The remote is being written. Stopping now can leave it half installed: start again to finish. The backup of its original files is kept.',
    message_kill_remote:
      'The remote is being written. On Windows, stopping ends the running step at once, without cleaning up: the remote can be left half installed until you start again. Writing the Linux 6.18 system is never cut short. The backup of its original files is kept.',
    message_uncut:
      'The Linux 6.18 system is being written. Cut short, it could leave the Hub unable to start, so the install stops only once this part has ended, within a few minutes. Keep the Hub plugged in until then.',
    message_uncut_remote:
      'The Linux 6.18 system is being written. Cut short, it could leave the remote unable to start, so the install stops only once this part has ended, within a few minutes. Keep the remote on its USB cable until then.',
    confirm_uncut: 'Stop after this part',
  },
  done: {
    recovery_title: 'The Hub is repaired',
    recovery_hint:
      'The Hub runs the Linux 6.18 system of this release, with its settings. A Hub whose install or rollback was cut short needs that tool run again. Its web UI can take a minute to answer.',
    recovery_remote_title: 'The remote is repaired',
    recovery_remote_hint: 'The remote runs Harmony-NG again, with its settings.',
    title: 'Harmony-NG is installed',
    address: 'Hub address',
    open_web_ui: 'Open the web UI',
    backup: 'Backup of the original firmware',
    backup_hint: 'Keep it: it puts the original firmware back on the Hub.',
    remote_hint:
      'Harmony-NG also runs on the Harmony screen remotes: install one now, or later from the start screen.',
    remote_title: 'Remote ready',
    remote_backup: 'Backup of the remote’s original files',
    remote_backup_hint: 'Keep it: it puts the original files back on the remote.',
    another: 'Another remote',
    another_hint: 'Another remote: unplug this one, plug in the next, then install it.',
    remote_ui: 'Remote interface (remote_ui)',
    paired: 'Paired with the Hub',
    unpaired: 'Not paired with a Hub yet',
    unpaired_hint:
      'On the remote, open Settings > System > RF Pairing & Link > Start Pairing to Hub, then click Pair in the Hub’s web app (Settings > Remotes) within 30 seconds.',
    finish: 'Finish',
    no_rollback:
      'The backup was skipped: without one, there is no way back to Logitech’s firmware on this Hub.',
    no_rollback_remote:
      'A backup was skipped: without it, there is no way back to this remote’s original firmware.',
  },
  remote: {
    open: 'Install a remote',
    title: 'Plug in the remote',
    intro:
      'For the Harmony Elite, 950, Pro 2400, Ultimate, Ultimate Home and Touch. Once it is plugged in, the install runs its steps one after the other in this window.',
    before: 'Before you start',
    unplug_hub: 'Unplug the Hub’s USB cable from this computer',
    plug_remote:
      'Plug in the remote with a USB data cable, on its bottom port (not the charging cradle)',
    steps: 'Steps',
    root_hint:
      'A remote with its original firmware, once: gives this computer access to it and saves its original files.',
    kernel6_hint:
      'The system the Harmony-NG interface runs on: 10 to 40 minutes the first time, with the backup; updated with each new release.',
    deploy_hint: 'The interface of the remote, updated with each new release.',
    next_remote:
      'Another remote: unplug this one, plug in the next and start again. With each new Harmony-NG release, install every remote again: the steps it already has are skipped.',
    no_answer:
      'A remote set up with an older release may not answer once plugged back in: restart it with the USB cable plugged in, then start again.',
    guide: 'Remote guide',
    start: 'Install on this remote',
    stopped: 'The install of the remote was stopped.',
    plug_direct:
      'Into a port of the computer itself: a hub, dock or monitor can make the backup very slow',
  },
  recovery: {
    open: 'Repair',
    title: 'Repair a Hub in USB recovery',
    intro:
      'For a Hub with USB recovery (U-Boot-NG) that no longer starts. The Linux 6.18 system of this release is written again; its settings, devices and activities stay.',
    before: 'Before you start',
    enter:
      'Unplug the Hub. Hold Pair while you plug it into this computer with a USB data cable, until its light turns amber.',
    auto: 'A Hub that keeps restarting by itself enters USB recovery on its own after seven tries: its light is amber. A Hub that hangs or was unplugged does not: use Pair.',
    pro: 'A Hub Pro 2400 is repaired over the network: connect it to this network with Ethernet.',
    remote:
      'A screen remote with USB recovery is repaired over USB: connect it to this computer and hold OK and Mute while it starts, until its screen shows the fastboot band. A remote whose system does not start shows it by itself.',
    steps: 'Steps',
    kernel6_hint: 'The kernel and the root file system of this release.',
    verify_hint: 'The Hub starts its system again.',
    start: 'Repair this Hub',
    stopped: 'The repair was stopped.',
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
  backup: {
    skip: 'Skip the backup',
    skip_hint_hub:
      'Only for a Hub whose original firmware you already saved. The installer asks before it goes on without a backup.',
    skip_hint_remote:
      'The installer already keeps a complete backup of this remote’s system when it finds one on this computer. Without one, it asks before it goes on.',
  },
  diagnose: {
    help: 'Something does not work?',
    hint: 'Check the way to the Hub and the remote, without installing anything',
    open: 'Diagnostics',
    title: 'Diagnostics',
    intro:
      'Checks this computer, and the Hub and the remote it reaches. Nothing is installed or changed on them.',
    computer: 'This computer',
    hub: 'Hub',
    remote: 'Remote',
    status_ok: 'OK',
    status_warn: 'Look at this',
    status_fail: 'Problem',
    running: 'Checking… A slow link can take a minute.',
    again: 'Check again',
    export: 'Export report',
    file: 'harmony-ng-diagnostics.log',
    saved: 'Report saved to {path}',
    report_hint:
      'The report holds these results and the debug log, with the log of the last install. It has no password, but names your Hubs and their network addresses: read it before you attach it to a public issue.',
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
  // install_hub.py's and install_remote.py's texts, by their message keys (docs/INSTALL_HUB_EVENTS.md,
  // Translated texts).
  script: {
    check: {
      system: '{system}',
      ssh_client: '{version}',
      no_ssh_client: 'The OpenSSH client was not found ({missing})',
      ssh_key: 'SSH key {name}',
      no_ssh_key: 'No Harmony-NG SSH key on this computer: the first install makes one',
      hub_no_usb: 'No Hub on USB',
      hub_usb: 'Hub on USB',
      hub_usb_ng: 'Hub on USB, with Harmony-NG',
      hubs: 'On the network: {names}',
      no_hubs: 'No Hub answered on the network',
      remote_no_usb: 'No remote on USB',
      remote_hid: 'Remote on USB, original firmware {version}',
      remote_driver: 'Remote on USB, but this computer has no driver for its USB network',
      remote_usb: 'Remote on USB, on its USB network',
      remote_address:
        'The USB network adapter has only the address {ip}, which does not reach the remote',
      address: 'USB network adapter at {ip}',
      ssh_silent: '{ip} does not answer on SSH (original firmware not opened yet, or restarting)',
      ssh_key_changed: 'The SSH host key of {ip} changed since this computer last saw it',
      ssh_timeout:
        'The SSH login at {ip} got no answer in time: the device may be busy or restarting. Check again in a minute',
      ssh_refused: 'root does not log in over SSH at {ip} with this computer’s key',
      ssh: 'root logs in over SSH at {ip}',
      kernel_version: 'Harmony-NG {version}, Linux {kernel}',
      kernel: 'Linux {kernel}',
      space: '{free} MB free in {folder}',
      no_api: 'Harmony-NG’s services do not answer on the Hub',
      channel_update: 'Update channel {channel}: {version} is available',
      channel: 'Update channel {channel}: up to date',
      plugins_stale: 'Plugins built for another platform, which do not start: {names}',
      plugins: 'Plugins that fit this system: {count}',
      no_speed: 'The speed test got no answer',
      speed_slow:
        'Slow USB link: {up} KB/s up, {down} KB/s down. Plug the cable into a port of the computer itself (not a hub, dock or monitor), or try another data cable',
      speed: 'Link: {up} KB/s up, {down} KB/s down',
    },
    detect: {
      recovery_searching: 'Looking for a Hub in USB recovery, on USB and on the network',
      recovery_usb: 'Found a Hub in USB recovery on USB ({version})',
      recovery_udp: 'Found a Hub Pro 2400 in recovery at {address} ({version})',
      recovery_remote: 'Found a remote in USB recovery on USB ({version})',
      looking: 'Looking for the Hub',
      ssh_system: 'The Hub at {ip} answers over SSH (Linux 6.18 system)',
      ssh_ng3: 'The Hub at {ip} answers over SSH (original kernel, Harmony-NG 3.x)',
      ssh_rooted: 'The Hub at {ip} answers over SSH (original firmware, already open)',
      lan: 'Hub on the network at {ip} (not open yet)',
      usb: 'Hub on USB',
      usb_ng: 'Hub on USB with Harmony-NG; root does not log in over SSH at {ip} yet',
      searching: 'Looking for Hubs on the network',
      remote_looking: 'Looking for the remote on USB',
      remote_ssh_stock: 'The remote answers over SSH (original kernel, already open)',
      remote_ssh_system: 'The remote answers over SSH (Linux 6.18 system)',
      remote_hid: '{model} on USB, original firmware {version}',
      remote_http: 'Remote on its USB network with the original firmware (not open yet)',
      remote_network: 'Remote on USB; its USB network does not answer yet',
    },
    network: {
      remote_after_root: 'The remote’s USB network comes up once it is opened',
      remote_up: 'The remote answers at {ip}',
      remote_waiting: 'Waiting for the remote’s USB network',
      remote_driver: 'Windows needs the remote’s USB network driver',
      remote_address:
        'Giving the remote’s USB network adapter an address (Windows asks for administrator rights)',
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
      remote_rooting: 'Opening the remote (SSH access, backup of its original files)',
    },
    backup: {
      ng3: 'The Hub no longer runs the original firmware: Harmony-NG is installed',
      system: 'The Hub no longer runs the original firmware: it runs the Linux 6.18 system',
      earlier: 'Taken before: {path}',
      saving: 'Backing up /cache and /data',
      saved: 'Saved and checked: {path}',
      remote_system: 'The remote already runs the Linux 6.18 system',
      remote_saving: 'Backing up the remote’s /data, /opt/luadraws and /etc',
      skipped_none: 'Skipped: no backup to go back to is on this computer',
    },
    kernel6: {
      recovery_writing: 'Writing the Linux 6.18 system of this release',
      recovery_kernel: 'Writing the kernel',
      recovery_root: 'Writing the root file system',
      recovery_linux: 'Writing the kernel of the remote',
      recovery_remote_done: 'The kernel of the remote is written',
      recovery_done: 'The kernel and the root file system are written',
      kept: 'The Hub keeps its Linux 6.18 system',
      moved: 'The Hub runs the Linux 6.18 system (moved from {old} to {new})',
      switching: 'Switching to the Linux 6.18 system',
      updating: 'Updating the Linux 6.18 system',
      unchanged: 'The Hub already has this kernel and root file system',
      done: 'The Hub runs the Linux 6.18 system',
      uboot_ng: 'The Hub runs the Linux 6.18 system, with USB recovery (U-Boot-NG)',
      uboot_ng_refused:
        'The Hub runs the Linux 6.18 system; USB recovery (U-Boot-NG) was not installed, nothing was written',
      remote_kept: 'The remote keeps its Linux 6.18 system',
      remote_preparing: 'Installing what the switch needs on the original kernel',
      remote_done: 'The remote runs the Linux 6.18 system',
      remote_unchanged: 'The remote already has this kernel and root file system',
    },
    deploy: {
      deploying: 'Installing Harmony-NG',
      done: 'Harmony-NG installed',
    },
    verify: {
      recovery_starting: 'Starting the Hub',
      recovery_done: 'The Hub started its system',
      recovery_remote_starting: 'Starting the remote',
      recovery_remote_done: 'The remote started its system',
      checking: 'Checking the services and the web UI',
      moved: 'The Hub moved from {old} to {new} after deployment',
      done: 'The services run and the web UI answers',
      plugins: 'Updating plugins for this system: {count}',
      done_plugins:
        'The services run and the web UI answers. Update these plugins in Settings, Plugins: {names}',
      done_plugins_unchecked:
        'The services run and the web UI answers. The plugins could not be checked: look in Settings, Plugins.',
      remote_checking: 'Checking that the remote’s interface runs',
      remote_paired: 'The remote’s interface {version} runs; the remote is paired with a Hub',
      remote_unpaired:
        'The remote’s interface {version} runs; the remote is not paired with a Hub yet',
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
        'The firmware is not the latest. Download and install the latest official firmware ({version}) first?',
      icons:
        '{file} was not found. Build it now (about 1,350 device and activity icons, from a remote backup on this computer when there is one, else from Logitech’s remote firmware)?',
      fallback_wifi_ssid: 'Fallback Wi-Fi network name (leave it empty to skip, for Ethernet only)',
      fallback_wifi_password: 'Fallback Wi-Fi password (empty for an open network)',
      method_update: 'Update {name} at {address} over the network (Harmony-NG)',
      method_install: 'Install on {name} at {address} (original firmware)',
      remote_driver:
        'Install the USB network driver for the remote now? Windows asks for administrator rights.',
      remote_switch:
        'The remote restarts on the Linux 6.18 system. Keep it charged and on its USB cable until it is back (10 to 40 minutes with its backup). Continue?',
    },
    error: {
      recovery_not_found: 'No Hub in USB recovery was found within {limit} s.',
      recovery_several: '{count} Hubs in USB recovery were found.',
      recovery_images: 'The Linux 6.18 system of this release cannot be used: {detail}',
      recovery_usb_access: 'The Hub in USB recovery cannot be opened: {detail}',
      recovery_not_hub:
        'The device in fastboot mode is not a Hub in USB recovery ({version}): nothing was written.',
      recovery_device: 'The Hub in USB recovery stopped answering: {detail}',
      recovery_write: 'Writing the {part} failed: {detail}',
      recovery_no_start: 'The Hub did not start its system within {limit} s.',
      recovery_remote_no_start: 'The remote did not start its system within {limit} s.',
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
      remote_unknown_kernel: 'The device at {ip} runs kernel {release}: not a Harmony remote.',
      remote_tool_missing: '{tool} was not found next to the installer.',
      remote_driver: 'The remote’s USB network has no driver on this computer.',
      remote_no_ssh:
        'The remote answers on SSH, but root does not log in with this computer’s key.',
      remote_address: 'The remote’s USB network adapter has no address on the remote’s network.',
      remote_ssh_silent: 'The remote is there at {ip}, but its SSH does not answer.',
      remote_no_answer:
        'The remote’s USB network is there, but the remote does not answer at {ip}.',
      remote_usb_access: '{details}',
      remote_none: 'No remote was found on USB.',
      remote_root_failed: 'Opening the remote stopped (exit status {status}); see the debug log.',
      remote_no_ssh_after_root: 'The remote was opened, but root does not log in over SSH at {ip}.',
      remote_backup_failed: 'No checked backup of the remote: nothing more is written to it.',
      remote_kernel6_required:
        'This Harmony-NG needs the Linux 6.18 system; the remote runs the original kernel.',
      remote_deploy_failed:
        'Installing Harmony-NG on the remote stopped (exit status {status}); see the debug log.',
      remote_kernel6_failed:
        'Writing the Linux 6.18 system to the remote stopped (exit status {status}); see the debug log.',
      remote_verify_ssh: 'SSH to the remote failed: its interface could not be checked.',
      remote_verify_ui: 'The remote’s interface (remote_ui) is not running.',
      remote_verify_version: 'The remote’s interface is not the one of this release.',
      remote_hub_on_usb: 'A Harmony Hub is on USB, not a remote.',
    },
    hint: {
      recovery_not_found:
        'Hold Pair while you plug in the Hub, until its light turns amber, then start again. A Hub Pro 2400 must be on this network over Ethernet.',
      recovery_several: 'Connect only the Hub to repair, then start again.',
      recovery_images: 'Use the installer of a complete Harmony-NG release.',
      recovery_usb_access:
        'On Linux, install the udev rule of the release (tools/udev/60-harmony.rules), plug the Hub in again, then start again.',
      recovery_not_hub: 'Unplug other devices in fastboot mode, such as a phone, and start again.',
      recovery_device:
        'Keep the Hub plugged in: it stays in USB recovery until a system is written. Start again; if its light is off, hold Pair while you plug it in.',
      recovery_write:
        'Keep the Hub plugged in and start again: it stays in USB recovery until a system is written.',
      recovery_no_start:
        'If its light is amber, it is in USB recovery again: start again, and send the exported log if it happens again.',
      recovery_remote_no_start:
        'If it shows the logo with the fastboot band, it is in USB recovery again: start again, and send the exported log if it happens again.',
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
      remote_kernel_write:
        'Read the last lines of the debug log: when they say the kernel write failed, do not restart the remote and run the install again at once.',
      remote_resume:
        'Run the install again: it checks the remote and skips the steps already done.',
      remote_driver:
        'Install the driver (Windows asks for administrator rights), then run the install again.',
      remote_driver_manual:
        'Windows could not install the remote’s USB network driver by itself. In Device Manager, right-click the remote (a USB serial device or COM port, or a device with a warning sign), then Update driver > Browse my computer for drivers > Let me pick from a list of available drivers on my computer > Network adapters > Microsoft > Remote NDIS Compatible Device, and confirm. When the list has no Network adapters, use Have Disk and open C:\\Windows\\INF\\netrndis.inf. Then run the install again.',
      remote_no_ssh:
        'Run the install on the computer that opened this remote: it has the remote’s SSH key.',
      remote_address_windows:
        'Run the install again and allow the change when Windows asks for administrator rights: only this adapter gets an address.',
      remote_address_command: 'Give it one in a terminal, then run the install again: {command}',
      remote_ssh_silent:
        'Restart the remote with the USB cable plugged in, then run the install again: with the original kernel, SSH over USB starts only when the remote starts with the cable plugged in.',
      remote_no_answer:
        'Restart the remote with the USB cable plugged in (a remote set up with an older release may give this computer no address until then), then run the install again.',
      remote_no_answer_windows:
        'Restart the remote with the USB cable plugged in (a remote set up with an older release may give this computer no address until then), then run the install again. If it still does not answer, install the remote’s USB network driver again (tools/setup_remote_driver.ps1, as administrator): it gives the adapter an address.',
      remote_usb_access:
        'Give this computer access to the remote (on Linux, the udev rule of the remote guide), then run the install again.',
      remote_plug:
        'Plug the remote in with a USB data cable on its bottom port (not the charging cradle), switch it on, then run the install again.',
      remote_restart:
        'Restart the remote with the USB cable plugged in, then run the install again.',
      remote_hub_on_usb:
        'Unplug the Hub’s USB cable, plug in the remote with a USB data cable on its bottom port, then run the install again.',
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
      remote_timeout:
        '{tool} did not end its step within {seconds} s and was ended: the remote may be half installed',
      remote_killed_half:
        '{tool} was ended in the middle of its step: the remote may be half installed',
      uncut: 'Do not unplug: this part is never cut short, a stop waits for its end',
      uncut_ended: 'The part that is never cut short has ended',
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
