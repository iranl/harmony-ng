import type { MessageKey } from '../../../lib/i18n/index.svelte';

/**
 * The MQTT topics an automation uses (docs/API.md 8.1), under the base topic: the reference of
 * docs/UI_INVENTORY.md 12.02. `retained` marks state the broker keeps for a new subscriber.
 */
export const MQTT_TOPICS: readonly { topic: string; key: MessageKey; retained?: boolean }[] = [
  { topic: 'status', key: 'ha.topic_status', retained: true },
  { topic: 'hub', key: 'ha.topic_hub', retained: true },
  { topic: 'activity_state', key: 'ha.topic_activity_state', retained: true },
  { topic: 'bt', key: 'ha.topic_bt', retained: true },
  { topic: 'rf', key: 'ha.topic_rf', retained: true },
  { topic: 'activity/set', key: 'ha.topic_activity_set' },
  { topic: 'send_command', key: 'ha.topic_send_command' },
  { topic: 'command/<device>/<command>', key: 'ha.topic_command' },
  { topic: 'cmd', key: 'ha.topic_cmd' },
  { topic: 'cmd/response', key: 'ha.topic_cmd_response' },
  { topic: 'sync', key: 'ha.topic_sync' },
  { topic: 'config', key: 'ha.topic_config', retained: true },
  { topic: 'inventory/index', key: 'ha.topic_inventory', retained: true },
  { topic: 'remote/<slot>/button', key: 'ha.topic_button' },
  { topic: 'sleep_timer/set', key: 'ha.topic_sleep_timer' },
];

/**
 * The Home Assistant script that sends commands through `<base>/send_command` (docs/UI_INVENTORY.md
 * 12.03), for `scripts.yaml`. It is code for Home Assistant, so its texts stay in English.
 */
export function sendCommandScript(baseTopic: string): string {
  return `harmony_send_command:
  alias: "Harmony Hub Send Command"
  description: "Send IR/BT command to device via Harmony Hub MQTT"
  mode: queued
  max: 20
  fields:
    device_id:
      description: "Target device ID (unique numeric or string ID)"
      example: "72918237"
      selector:
        text: {}
    device:
      description: "Target device name (display name)"
      example: "Samsung TV"
      selector:
        text: {}
    command:
      description: "Command or list of commands"
      example: "InputHdmi2"
      required: true
    delay_secs:
      description: "Delay between commands in seconds"
      example: 0.4
      default: 0.4
      selector:
        number:
          min: 0
          max: 10
          step: 0.1
          unit_of_measurement: "s"
    hold_secs:
      description: "Hold duration in seconds"
      example: 0
      default: 0
      selector:
        number:
          min: 0
          max: 5
          step: 0.1
          unit_of_measurement: "s"
    num_repeats:
      description: "Times to repeat command"
      example: 1
      default: 1
      selector:
        number:
          min: 1
          max: 20
          step: 1
  sequence:
    - action: mqtt.publish
      data:
        topic: ${yamlString(`${baseTopic}/send_command`)}
        payload: >-
          {{ ({
            'command': [command] if command is string else command,
            'delay_secs': delay_secs | default(0.4, true) | float,
            'hold_secs': hold_secs | default(0, true) | float,
            'num_repeats': num_repeats | default(1, true) | int
          } | combine({'device_id': device_id} if device_id is defined and device_id != '' else {'device': device})) | to_json }}
`;
}

/** The Hub's limits for one `send_command` (docs/API.md 10.3). */
export const ACTION_LIMITS = {
  commands: 32,
  repeats: 50,
  delaySecs: 60,
  holdSecs: 10,
} as const;

/** One automation step that calls the script above (docs/UI_INVENTORY.md 12.04). */
export interface ActionOptions {
  deviceId: string;
  deviceName: string;
  commands: readonly string[];
  delaySecs: number;
  holdSecs: number;
  repeats: number;
  /** Six more spaces, to paste under an automation's `actions:`. */
  indent: boolean;
  /** Name the device by id (recommended: a rename does not break it) or by name. */
  byId: boolean;
}

/** A YAML double-quoted scalar: JSON's escapes are valid YAML. */
function yamlString(text: string): string {
  return JSON.stringify(text);
}

// Plain words YAML reads as something other than text (Home Assistant's parser is YAML 1.1).
const YAML_WORDS = /^(y|yes|n|no|true|false|on|off|null)$/i;

/**
 * A plain scalar when YAML reads it as the same text, else a quoted one: a number (the digit
 * commands `0` to `9`), a yes/no word, or a name with `:` or `#` would not stay a command name.
 */
function yamlScalar(text: string): string {
  return /^[A-Za-z_][A-Za-z0-9_.-]*( [A-Za-z0-9_.-]+)*$/.test(text) && !YAML_WORDS.test(text)
    ? text
    : yamlString(text);
}

// eslint-disable-next-line no-control-regex -- a line break would end the YAML comment
const CONTROL = /[\u0000-\u001f\u007f]/g;

/**
 * The step, as the legacy builder wrote it (android-app updateHaActionYaml), with each value
 * quoted where YAML needs it: a device name or command with `:` or `#` would not parse otherwise.
 */
export function actionYaml(options: ActionOptions): string {
  const p0 = options.indent ? '      ' : '';
  const p1 = `${p0}  `;
  const p2 = `${p1}  `;
  const p3 = `${p2}  `;
  const lines = [`${p0}- action: script.harmony_send_command`, `${p1}data:`];
  if (options.byId) {
    const comment = options.deviceName.replace(CONTROL, ' ').trim();
    lines.push(`${p2}device_id: ${yamlString(options.deviceId)}${comment ? `  # ${comment}` : ''}`);
  } else {
    lines.push(`${p2}device: ${yamlString(options.deviceName)}`);
  }
  lines.push(`${p2}command:`);
  for (const command of options.commands) lines.push(`${p3}- ${yamlScalar(command)}`);
  lines.push(`${p2}delay_secs: ${options.delaySecs}`);
  lines.push(`${p2}hold_secs: ${options.holdSecs}`);
  if (options.repeats > 1) lines.push(`${p2}num_repeats: ${options.repeats}`);
  return lines.join('\n');
}

/** Moves the item at `from` one place up (-1) or down (1); out of range leaves the list as is. */
export function moveItem<T>(items: readonly T[], from: number, by: -1 | 1): T[] {
  const to = from + by;
  if (from < 0 || from >= items.length || to < 0 || to >= items.length) return [...items];
  const next = [...items];
  [next[from], next[to]] = [next[to], next[from]];
  return next;
}
