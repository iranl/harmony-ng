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
    device_settings: 'Device settings',
    settings_section: 'Settings',
    remote_settings: 'Remote',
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
    commands: {
      one: '{count} command',
      other: '{count} commands',
    },
  },
  devices: {
    search: 'Search devices and commands',
    search_commands: 'Search commands',
    commands: 'Commands',
    commands_tab: 'Commands ({count})',
    views: 'Device views',
    none: 'There are no devices on this Hub yet.',
    all_hidden:
      'All devices are hidden from this tab. Clear "Hide in Devices tab" in the device settings to show one.',
    no_match: 'No device or command matches "{query}".',
    no_command_match: 'No command matches "{query}".',
    no_commands: 'This device has no commands yet.',
    not_found: 'This device is not on the Hub.',
    load_failed: 'The devices could not be read from the Hub: {error}',
    refresh_failed: 'This list may be out of date: the Hub could not be read again.',
    transport_ir: 'IR',
    transport_bluetooth: 'Bluetooth',
    transport_network: 'Network',
    transport_mqtt: 'MQTT',
    transport_plugin: 'Plugin',
    transport_ha: 'Home Assistant',
    state: 'Device state',
    state_on: 'On',
    state_off: 'Off',
    state_unknown: 'State unknown',
    state_volume: 'Vol {volume}',
    state_muted: 'Muted',
    state_playing: 'Playing',
    state_paused: 'Paused',
    state_idle: 'Idle',
    sent: 'Sent {command} to {device}',
    send_failed: 'Could not send {command}: {error}',
    send_unreachable: 'Could not send {command}: the Hub did not answer.',
    power: 'Power',
    turn_on: 'Turn on',
    toggle_power: 'Power on or off',
    remote_later:
      'The remote for this device is not available yet. Send its commands from Commands.',
    show_commands: 'Show commands',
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
