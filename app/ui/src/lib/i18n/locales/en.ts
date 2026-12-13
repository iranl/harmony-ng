/**
 * English is the reference catalogue: its shape is the type every other catalogue must match.
 *
 * Keys are lower case with underscores and are looked up with a dotted path (`terms.turn_off`).
 * A message is either a string or a plural object keyed by `Intl.PluralRules` categories; see
 * `src/lib/i18n/README.md` for the syntax.
 */

/** A plural message: at least `other`, optionally the categories the language uses. */
export type PluralMessage = Partial<Record<Intl.LDMLPluralRule, string>> & { other: string };

export type Message = string | PluralMessage;

const en = {
  terms: {
    activity: 'Activity',
    device: 'Device',
    command: 'Command',
    input: 'Input',
    remote: 'Remote',
    hub: 'Hub',
    turn_off: 'Turn off',
    fix_it: 'Fix it',
  },
  app: {
    name: 'Harmony-NG',
    loading: 'Loading…',
  },
  nav: {
    remote: 'Remote',
    activities: 'Activities',
    devices: 'Devices',
    settings: 'Settings',
    primary: 'Primary',
    not_found: 'Page not found',
    not_found_body: 'The address does not match a screen.',
    open_remote: 'Open Remote',
    route_error: 'This screen could not be loaded.',
  },
  screen: {
    activity_editor: 'Edit activity',
    device: 'Device',
    device_commands: 'Commands',
    settings_section: 'Settings',
    remote_settings: 'Remote settings',
    gallery: 'Component gallery',
    placeholder: 'This screen is not available yet.',
  },
  actions: {
    save: 'Save',
    cancel: 'Cancel',
    close: 'Close',
    retry: 'Retry',
    delete: 'Delete',
    back: 'Back',
    show_password: 'Show password',
    hide_password: 'Hide password',
  },
  counts: {
    activities: {
      one: '{count} activity',
      other: '{count} activities',
    },
  },
  kpkg: {
    title: 'Drivers',
    usb_storage: 'USB storage',
    usb_wifi: 'USB Wi-Fi adapter',
    installing: 'Installing from the update source…',
    installed: 'Installed',
    restart: 'Installed: restart the Hub to use the adapter',
    needed_adapter: 'Adapter {driver} found: install its drivers to use it',
    needed_usb_data: 'The data are on a USB stick: install its drivers',
    missing: 'Not installed: the Hub downloads it when needed',
    failed: 'Last try failed: {message}',
    update_required: 'Comes with the newer system on the update source: update the Hub',
    install: 'Install',
    remove: 'Remove',
    update: 'Update the Hub',
    updating: 'Update started: the Hub restarts when it is installed',
  },
  session: {
    title: 'Sign in',
    username: 'User name',
    password: 'Password',
    submit: 'Sign in',
    invalid: 'Wrong user name or password.',
    locked: {
      one: 'Too many attempts: try again in {count} second.',
      other: 'Too many attempts: try again in {count} seconds.',
    },
    unreachable: 'The Hub did not answer: check the connection and try again.',
  },
  settings: {
    hub: 'Hub',
    remotes: 'Remotes',
    bluetooth: 'Bluetooth',
    integrations: 'Integrations',
    network: 'Network',
    plugins: 'Plugins',
    users: 'Users and access',
    backup: 'Backup',
    system: 'System',
    hubs: 'Hubs',
    app: 'App',
  },
  account: {
    title: 'Account',
    signed_in: 'Signed in as {name}',
    role_admin: 'Administrator',
    role_user: 'User',
    open: 'Sign-in is off',
    open_detail: 'Everyone who reaches the Hub has full access.',
    sign_out: 'Sign out',
    sign_out_title: 'Sign out?',
    sign_out_message: 'You will need your password to use the app again on this device.',
  },
  access: {
    admin: 'Admin',
    admin_only_page:
      'This page is for administrators: sign in with an administrator account to open it.',
  },
  unsaved: {
    title: 'Discard changes?',
    message: 'The changes on this page are not saved yet.',
    discard: 'Discard',
    keep_editing: 'Keep editing',
  },
  dry_run: {
    banner: 'Dry run on: nothing goes out over infrared, Bluetooth or MQTT.',
    turn_off: 'Turn off',
    turn_off_failed: 'Dry run is still on: the Hub could not turn it off. Try again.',
  },
  rf: {
    service_off: 'The RF service is off: remotes do not pair and their keys do nothing.',
    service_stopped: 'The RF service is not running: remotes come back once it has started.',
    turn_on: 'Turn on',
    turned_on: 'RF service on: it starts in a few seconds.',
    receiver: 'Receiver',
    radio_firmware: 'Radio firmware',
    hub_address: 'Hub RF address',
    pairing: 'Pairing',
    pairing_closed: 'Closed',
    pairing_open: 'Open for 30 seconds',
    pairing_open_slot: 'Open for 30 seconds: the next remote joins slot {slot}',
    pairing_help:
      'On a touchscreen remote, open Settings, then Pair Remote. On a Companion, hold its pairing buttons.',
    cancel_pairing: 'Cancel pairing',
    unknown: 'Unknown',
    none: 'None',
    refresh: 'Refresh',
    sync_now: 'Sync now',
    synced: 'The remotes show the current activity again.',
    push: 'Push settings',
    pushed: 'Settings sent to the remotes.',
    unpair_all: 'Unpair all',
    unpair_all_title: 'Unpair every remote?',
    unpair_all_message: {
      one: '{count} remote stops working with this Hub until it is paired again.',
      other: '{count} remotes stop working with this Hub until they are paired again.',
    },
    unpair_all_dongles: {
      one: 'The USB dongle is unpaired too.',
      other: 'The {count} USB dongles are unpaired too.',
    },
    unpaired_all: 'Every remote is unpaired.',
    remotes: 'Remotes',
    slot: 'Slot {slot}',
    empty: 'Empty',
    unknown_remote: 'Harmony remote',
    pair: 'Pair',
    pair_slot: 'Pair a remote to slot {slot}',
    pairing_started: 'Pairing open for slot {slot}.',
    firmware: 'Firmware',
    settings_version: 'Settings version',
    in_sync: 'In sync',
    update_pending: 'Update pending',
    address: 'RF address',
    battery: 'Battery',
    battery_level: '{percent}% · {voltage} V',
    battery_charging: '{percent}% · {voltage} V · charging',
    battery_waiting: 'Waiting for its first report',
    last_seen: 'Last seen',
    last_seen_never: 'Not since the Hub started',
    link: 'Link',
    link_counts:
      '{frames} frames received · {acked} acknowledged · {retries} resent · {naks} refused by the Hub radio',
    acked: '{percent}% of {count}',
    keys_lost: '{lost} of {count} key presses lost',
    actions: 'Actions for slot {slot}',
    wake: 'Wake',
    woken: 'Waking the remote in slot {slot}.',
    sleep: 'Sleep',
    slept: 'The remote in slot {slot} goes to sleep.',
    settings: 'Settings',
    pull: 'Get its settings',
    pull_title: 'Get the settings of the remote in slot {slot}?',
    pull_message: 'The remote’s own settings replace the ones the Hub keeps for it.',
    pulled: 'The remote sends its settings: they show here in a few seconds.',
    unpair: 'Unpair',
    unpair_title: 'Unpair {name}?',
    unpair_message: 'It stops working with this Hub until it is paired again.',
    unpaired: 'Slot {slot} is free.',
    failed: 'The action failed: {error}',
    locked: 'Locked while the remote in slot {slot} updates.',
    update: 'Update',
    update_available: 'An update is available.',
    update_usb: 'Older than 2.4.0: install one update over USB, then the next ones come over RF.',
    update_same_build:
      'The remote reports {version}. RF carries three version fields, so a development build installed over USB also shows as {version}: this update may install the same build again.',
    update_title: 'Update {name}?',
    update_message:
      'Keep the remote near the Hub with more than 40% battery. It cannot be used until the update is installed, a few minutes.',
    update_start: 'Start the update',
    update_progress: 'Update of slot {slot}',
    ota_preparing: 'Downloading and checking the update…',
    ota_sending: 'Sending the update: {percent}% ({sent} of {total} KB)',
    ota_installing: 'Sent: the remote installs the update and restarts.',
    ota_failed: 'The update failed: {error}',
    ota_stopped: 'The update stopped before the end. Update again to resume it.',
    banner_ota_preparing: 'Preparing the update of the remote in slot {slot}…',
    banner_ota: 'Updating the remote in slot {slot}: {percent}%. Keep it near the Hub.',
    banner_pending: 'Remote settings changed: push them to the remotes.',
    banner_pending_slot: 'Remote settings changed for slot {slot}: push them to the remote.',
    banner_push: 'Push to remote',
    pending_details: 'Pending changes',
    summary_off: 'RF service off',
    summary_none: 'No remote paired',
    summary_count: {
      one: '{count} remote',
      other: '{count} remotes',
    },
  },
  remote_settings: {
    load_failed: 'The settings of this remote could not be read.',
    no_remote: 'No remote in slot {slot}.',
    no_settings: 'This remote has no screen, so it has no settings.',
    activities: 'Activities',
    language: 'Language',
    confirm_activity: 'Confirm activity switch',
    confirm_activity_detail: 'A second tap or OK starts the activity',
    numpad: 'Number pad',
    numpad_detail: 'On the screen of every activity',
    headless: 'Headless',
    headless_detail: 'No screen, touch or motion: the remote only sends its keys',
    headless_title: 'Turn the screen off?',
    headless_message:
      'In headless mode the screen, the touch and the motion sensor are off: the remote shows nothing and only sends its keys.',
    headless_continue: 'Continue',
    headless_confirm_title: 'The screen stays black',
    headless_confirm_message:
      'To turn it back on, come back to this page and turn Headless off. Nothing changes until you save.',
    headless_confirm: 'Turn the screen off',
    display: 'Display',
    brightness: 'Brightness',
    brightness_less: 'Dimmer',
    brightness_more: 'Brighter',
    timeout: 'Screen timeout',
    seconds: '{count} s',
    backlight: 'Button backlight',
    backlight_off: 'Always off',
    backlight_awake: 'On while the remote is awake',
    backlight_night: 'During the night only',
    night_start: 'Night starts',
    night_end: 'Night ends',
    theme: 'Theme',
    theme_classic: 'Classic',
    theme_dark: 'Dark',
    theme_light: 'Light',
    theme_colourful: 'Colourful',
    layout: 'Home layout',
    layout_theme: 'The theme’s',
    layout_list: 'List',
    layout_grid: 'Grid',
    layout_carousel: 'Carousel',
    layout_locked: 'A list while the physical buttons navigate',
    font_size: 'Text size',
    font_normal: 'Normal',
    font_large: 'Large',
    font_xlarge: 'Extra large',
    touch: 'Touch',
    touchscreen: 'Touchscreen',
    touchscreen_detail: 'Off: the buttons under the screen move through it',
    cap_buttons: 'Touch buttons',
    cap_buttons_detail: 'Activities and Devices, under the screen',
    sensitivity: 'Touch sensitivity',
    sensitivity_low: 'Low',
    sensitivity_normal: 'Normal',
    sensitivity_high: 'High',
    physical_nav: 'Physical button navigation',
    physical_nav_detail: 'The buttons move through the screen; the home layout is a list',
    power: 'Power',
    gyro: 'Wake on motion',
    gyro_detail: 'Off saves battery',
    system: 'System',
    debug: 'Power debug log',
    debug_detail: 'Written to /tmp/power_debug.log on the remote',
    save: 'Save and send',
    saved: 'Saved. A remote that is asleep gets the settings when it wakes.',
    save_failed: 'The settings were not saved: {error}',
  },
  errors: {
    generic: 'Something went wrong: {error}',
    hub_unreachable: 'Hub unreachable',
    hub_sign_in: 'Sign-in required on this Hub',
  },
};

type Widen<T> = T extends string
  ? string
  : T extends { other: string }
    ? PluralMessage
    : { [K in keyof T]: Widen<T[K]> };

/** The shape every catalogue must match; derived from English, the source of truth. */
export type Catalog = Widen<typeof en>;

type Leaves<T> = {
  [K in keyof T & string]: T[K] extends string
    ? K
    : T[K] extends { other: string }
      ? K
      : `${K}.${Leaves<T[K]>}`;
}[keyof T & string];

/** Every dotted key the catalogue defines, e.g. `terms.activity`. */
export type MessageKey = Leaves<typeof en>;

export default en;
