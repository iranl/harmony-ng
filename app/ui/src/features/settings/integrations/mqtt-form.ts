import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type {
  MqttConfig,
  MqttSaveRequest,
  MqttStatus,
  MqttStatusResponse,
} from '../../../lib/services/types';
import { byteLength } from '../../../lib/util/text';

/** The broker settings as the page edits them (docs/API.md 8.1). */
export interface MqttForm {
  enabled: boolean;
  host: string;
  port: number;
  username: string;
  /** Empty: the stored password is kept. */
  password: string;
  baseTopic: string;
  clientId: string;
  discoveryPrefix: string;
  haDiscovery: boolean;
}

export type MqttField = 'host' | 'port' | 'baseTopic' | 'clientId' | 'discoveryPrefix';

export const DEFAULT_BASE_TOPIC = 'harmony/hub';
const DEFAULT_PORT = 1883;
const DEFAULT_DISCOVERY_PREFIX = 'homeassistant';

/** The form as stored, with the Hub's defaults for what a first configuration lacks. */
export function mqttForm(config: Partial<MqttConfig> | undefined): MqttForm {
  return {
    enabled: config?.enabled ?? false,
    host: config?.host ?? '',
    port: config?.port || DEFAULT_PORT,
    username: config?.username ?? '',
    password: '',
    baseTopic: config?.baseTopic || DEFAULT_BASE_TOPIC,
    clientId: config?.clientId ?? '',
    discoveryPrefix: config?.discoveryPrefix || DEFAULT_DISCOVERY_PREFIX,
    haDiscovery: config?.haDiscovery !== false,
  };
}

/** The broker's state from `GET /api/mqtt-status`, until the Hub pushes an `mqtt_status`. */
export function mqttStatusOf(response: MqttStatusResponse): MqttStatus {
  const { enabled, haDiscovery } = mqttForm(response.config);
  return { ...response, enabled, haDiscovery };
}

const TEXT_FIELDS = ['host', 'username', 'baseTopic', 'clientId', 'discoveryPrefix'] as const;

/**
 * What a save sends: the fields that differ from what the Hub stored, since a field left out
 * keeps its value, and a typed password. An empty password is never sent: it would keep the
 * stored one anyway. An empty user name removes the stored password with it.
 */
export function mqttChanges(form: MqttForm, saved: MqttForm): MqttSaveRequest {
  const change: MqttSaveRequest = {};
  if (form.enabled !== saved.enabled) change.enabled = form.enabled;
  if (form.port !== saved.port) change.port = form.port;
  if (form.haDiscovery !== saved.haDiscovery) change.haDiscovery = form.haDiscovery;
  for (const field of TEXT_FIELDS) {
    const value = form[field].trim();
    // The Hub ignores an empty client id and keeps the stored one (or makes one): not a change.
    if (value !== saved[field] && (value || field !== 'clientId')) change[field] = value;
  }
  if (form.password) change.password = form.password;
  return change;
}

// The Hub's buffers (payload/source/hub_mqtt.c): it cuts a longer value.
const MAX_HOST_BYTES = 127;
const MAX_TOPIC_BYTES = 127;
const MAX_PREFIX_BYTES = 63;

/** A topic the Hub publishes under: no wildcard, no empty level. */
const TOPIC = /^[^#+/\s]+(\/[^#+/\s]+)*$/;

/** The problem of each field the Hub would refuse, cut or ignore, as a message key. */
export function mqttErrors(form: MqttForm): Partial<Record<MqttField, MessageKey>> {
  const errors: Partial<Record<MqttField, MessageKey>> = {};
  const host = form.host.trim();
  if (form.enabled && !host) errors.host = 'mqtt.error_host_empty';
  else if (byteLength(host) > MAX_HOST_BYTES || /\s/.test(host)) errors.host = 'mqtt.error_host';
  if (!Number.isInteger(form.port) || form.port < 1 || form.port > 65535) {
    errors.port = 'mqtt.error_port';
  }
  const base = form.baseTopic.trim();
  if (!TOPIC.test(base) || byteLength(base) > MAX_TOPIC_BYTES)
    errors.baseTopic = 'mqtt.error_topic';
  const prefix = form.discoveryPrefix.trim();
  if (!TOPIC.test(prefix) || byteLength(prefix) > MAX_PREFIX_BYTES) {
    errors.discoveryPrefix = 'mqtt.error_topic';
  }
  if (/\s/.test(form.clientId.trim())) errors.clientId = 'mqtt.error_client_id';
  return errors;
}
