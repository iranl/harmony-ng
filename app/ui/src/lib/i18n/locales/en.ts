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
  commands: {
    title: 'Commands & Macros',
    empty: 'This device has no saved commands yet.',
    not_found: 'Device not found.',
    new_macro: 'New sequence',
    edit_macro: 'Edit sequence',
    edit_behavior: 'Edit hold behavior',
    test: 'Test',
    edit: 'Edit',
    remove: 'Delete',
    macro_badge: 'Macro',
    macro_steps_count: '{count} steps',
    hold_class_label: 'Hold behavior',
    hold_class_auto: 'Auto (Protocol default)',
    hold_class_repeatable: 'Repeatable (repeat while held)',
    hold_class_fire_once: 'Fire once (single trigger)',
    macro_name_label: 'Command name',
    macro_name_placeholder: 'e.g. TheaterMode',
    macro_steps_hint: 'Combine commands across transports with delays (ms) and holds (ms).',
    add_cmd_step: 'Add command',
    add_delay_step: 'Add wait',
    delay_ms_label: 'Wait (ms)',
    hold_ms_label: 'Hold (ms)',
    step_command_label: 'Command',
    move_up: 'Move up',
    move_down: 'Move down',
    save_and_test: 'Save & test',
    saved: 'Command saved.',
    sent: 'Command sent.',
    deleted: 'Command deleted.',
    need_name_and_step: 'Enter a command name and add at least one step.',
    no_base_commands: 'Add a device command before creating a macro.',
    open_commands: 'Commands & sequences',
  },
  remotes: {
    title: 'Remote settings & keys',
    slot_label: 'Slot {slot}',
    ble_slot_label: 'Bluetooth remote (B25)',
    input_settings: 'Input & RF reliability',
    key_ack_label: 'Key delivery ACK & retry',
    key_ack_desc: 'Acknowledge key press and release frames and retry once if dropped.',
    long_press_ms: 'Long press threshold (ms)',
    double_press_ms: 'Double press window (ms)',
    save_settings: 'Save settings',
    settings_saved: 'Remote settings saved.',
    scope_label: 'Mapping scope',
    scope_activity: 'Activity',
    scope_device: 'Device',
    scope_layer: 'Key layer',
    context_activity: 'Activity',
    context_device: 'Device',
    context_layer: 'Key layer',
    off_idle: 'Off / Idle (Default)',
    new_layer: 'New layer',
    layer_name_prompt: 'New layer name',
    create_layer: 'Create',
    delete_layer: 'Delete layer',
    no_layers: 'No key layers created yet.',
    hard_keys_section: 'Keys & gestures',
    screen_buttons_section: 'On-screen buttons',
    favorites_section: 'Favorites',
    stage_short: 'Short press',
    stage_long: 'Long press',
    stage_double: 'Double press',
    action_type: 'Action type',
    action_none: 'Unmapped (do nothing)',
    action_command: 'Device command',
    action_activity_start: 'Start activity',
    action_activity_stop: 'Stop activity (Power off)',
    action_help: 'Activity help',
    action_sleep_timer: 'Sleep timer',
    action_layer_toggle: 'Toggle key layer',
    target_device: 'Target device',
    target_command: 'Command',
    target_activity: 'Target activity',
    target_layer: 'Target layer',
    default_layer_opt: 'Active activity layer (default)',
    layer_on_cmd: 'Feedback command when turned on (optional)',
    layer_off_cmd: 'Feedback command when turned off (optional)',
    sleep_minutes: 'Minutes (0 cancels, blank opens menu)',
    confirm_press: 'Require second press to confirm',
    multi_badge: 'Long / Double',
    save_map: 'Save map to Hub',
    push_config: 'Push to remote',
    map_saved: 'Remote map saved to Hub.',
    config_pushed: 'Push to remote requested.',
    edit_key: 'Edit key',
    unmapped: 'Unmapped',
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
  remote: {
    off_title: 'Everything’s off',
    off_subtitle: 'What do you want to do?',
    unknown_title: 'State unknown',
    unknown_subtitle: 'The Hub does not answer: what is on is not known.',
    unreachable: 'The Hub does not answer: its activities show once it is back.',
    no_devices: 'This Hub has no devices yet.',
    add_first_device: 'Add your first device',
    no_activities: 'No activities yet.',
    create_activity: 'Create an activity',
    no_hub: 'No Hub yet: add the Hub this app controls.',
    manage_hubs: 'Manage Hubs',
    running: 'Running',
    waiting: 'Waiting for the Hub…',
    step_sent: 'Sent',
    steps: 'Steps',
  },
  activity: {
    banner: 'Activities',
    power_off: 'Power Off',
    starting: 'Starting {name}…',
    switching: 'Switching activity…',
    stopping: 'Turning off…',
    step: 'Step {step} of {total}',
    next: 'Next: {name}',
    next_off: 'Next: turn everything off',
    failed_start: {
      one: '{count} step of {name} was not sent.',
      other: '{count} steps of {name} were not sent.',
    },
    failed_stop: {
      one: '{count} step of turning off was not sent.',
      other: '{count} steps of turning off were not sent.',
    },
    unknown_device: 'Unknown device',
    unknown_command: 'Unknown command',
    not_sent: 'Not sent',
    fix: 'Fix',
    stop: 'Stop',
    resent: 'Sent again.',
    resent_toggles: 'Sent again, except the power key of {devices}: check that they are on.',
    start_failed: 'Could not start {name}: {error}',
    power_off_failed: 'Could not turn off: {error}',
    cancel_failed: 'Could not cancel: {error}',
    resend_failed: 'Could not send again: {error}',
    sleep_timer: 'Sleep timer',
    sleep_left: {
      one: 'Off in {count} minute',
      other: 'Off in {count} minutes',
    },
    sleep_minutes: {
      one: '{count} minute',
      other: '{count} minutes',
    },
    sleep_hours: {
      one: '{count} hour',
      other: '{count} hours',
    },
    sleep_cancel: 'Cancel the timer',
    sleep_failed: 'Could not set the sleep timer: {error}',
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
