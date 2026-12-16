import type { Device } from '../../../lib/services/types';

/** The Hub's default template (hub_mqtt.c, `mqtt_dispatch_button_pulse_topic`). */
const DEFAULT_TEMPLATE = '{root}/button/{device}/{command}';
const BASE = ['{base_topic}', '{baseTopic}', '{base}', '{root}'];
const DEVICE = ['{device_id}', '{deviceId}', '{device}', '{deviceName}'];
const COMMAND = ['{command}', '{button}'];
/** The pulse the Hub gives a device without `mqttPulseMs` (docs/API.md 8.1). */
export const MQTT_PULSE_MS = 1000;

/** Puts the value in place of the first spelling the topic holds, once, as the Hub's `replace_token`. */
function replaceToken(topic: string, names: readonly string[], value: string): string {
  const name = names.find((spelling) => topic.includes(spelling));
  if (name === undefined) return topic;
  const at = topic.indexOf(name);
  return topic.slice(0, at) + value + topic.slice(at + name.length);
}

/**
 * The topic a command of an MQTT device publishes on (docs/API.md 8.1): the device's template,
 * else the default; the base topic in its place, or before a template that starts with `/`; the
 * device's name (its id without one) for every spelling of the device, and the command's name.
 */
export function mqttTopic(device: Device, baseTopic: string, command: string): string {
  let topic = (typeof device.mqttTopic === 'string' && device.mqttTopic) || DEFAULT_TEMPLATE;
  if (BASE.some((name) => topic.includes(name))) topic = replaceToken(topic, BASE, baseTopic);
  else if (topic.startsWith('/')) topic = baseTopic + topic;
  topic = replaceToken(topic, DEVICE, device.name || device.id);
  return replaceToken(topic, COMMAND, command);
}

/** The pulse of the device's commands, in milliseconds. */
export function mqttPulseMs(device: Device): number {
  const pulse = Number(device.mqttPulseMs);
  return Number.isInteger(pulse) && pulse > 0 ? pulse : MQTT_PULSE_MS;
}

/** Common commands of an MQTT device (legacy `#addModeMqtt`), as names to start from. */
export const MQTT_ACTIONS: readonly string[] = [
  'PowerToggle',
  'PowerOn',
  'PowerOff',
  'VolumeUp',
  'VolumeDown',
  'Mute',
  'Play',
  'Pause',
  'ChannelUp',
  'ChannelDown',
  'Select',
  'LightOn',
  'LightOff',
];
