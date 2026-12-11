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
    remote_settings: 'Remote',
    add_remote: 'Add remote',
    gallery: 'Component gallery',
    placeholder: 'This screen is not available yet.',
  },
  add_remote: {
    intro: 'Pick the kind of remote to add.',
    kind_label: 'Kind of remote',
    harmony: 'Harmony remote',
    harmony_desc: 'Elite, Ultimate, Companion or Smart Control, over the Hub’s radio',
    harmony_steps: 'Start pairing, then put the remote in pairing mode within 30 seconds.',
    harmony_waiting: 'Waiting for the remote…',
    harmony_paired: 'Paired {name} in slot {slot}.',
    harmony_paired_unnamed: 'Paired a remote in slot {slot}.',
    harmony_ended: 'No remote paired before the window closed.',
    open_settings: 'Remote settings',
    ble: 'Bluetooth remote',
    ble_desc: 'A Bluetooth LE remote, such as the Homatics B25',
    ble_steps: 'Put the remote in pairing mode, then search.',
    ble_scanning: 'Searching for Bluetooth remotes…',
    ble_none: 'No Bluetooth remote found.',
    ble_pick: 'Pick your remote',
    ble_unnamed: 'Unnamed remote',
    ble_pairing: 'Pairing {addr}…',
    ble_paired: 'The remote is connected.',
    ble_failed: 'The remote did not connect. Try again.',
    bd: 'PlayStation 3 BD Remote',
    bd_desc: 'Sony’s Blu-ray remote: the Hub passes its keys to the PS3',
    bd_steps: 'Hold START and ENTER on the BD Remote, then search while you keep holding them.',
    bd_no_ps3:
      'Register the Hub with your PS3 first (Settings, Bluetooth, PS3 profile), so the Hub has somewhere to send the keys.',
    bd_searching: 'Looking for a BD Remote in pairing mode…',
    bd_registered: 'Registered {addr}. Its keys now go to the PS3.',
    bd_not_found: 'No BD Remote in pairing mode found. Hold START and ENTER, then search again.',
    bd_current: 'Registered remote: {addr}',
    bd_connected: 'Connected',
    bd_idle: 'Idle',
    search: 'Search',
    start_pairing: 'Start pairing',
    stop: 'Stop',
    try_again: 'Try again',
    forget: 'Forget remote',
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
