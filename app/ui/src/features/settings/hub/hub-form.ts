import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { HubSettingsChange } from '../../../lib/services/hubSettings';
import type { HubSettings } from '../../../lib/services/types';
import { byteLength } from '../../../lib/util/text';

/** The front light while the Hub runs normally (docs/API.md 1.9). */
export const LED_MODES = ['green', 'amber', 'red', 'off'] as const;

export type LedMode = (typeof LED_MODES)[number];

/** The settings the Hub page edits, as its fields hold them. */
export interface HubForm {
  hub_name: string;
  timezone: string;
  ntp_server: string;
  led_mode: LedMode;
  led_ack: boolean;
}

export type HubFormField = keyof HubForm;

// Older values the Hub still accepts, as it shows them; any other value shows green.
const LEGACY_LED: Readonly<Record<string, LedMode>> = {
  always_on: 'green',
  always_off: 'off',
  orange: 'amber',
  flashing_slow: 'green',
  flashing_fast: 'green',
};

export function ledMode(stored: string): LedMode {
  const mode = stored.toLowerCase();
  return LEGACY_LED[mode] ?? (LED_MODES as readonly string[]).find((m) => m === mode) ?? 'green';
}

export function hubForm(settings: HubSettings): HubForm {
  return {
    hub_name: settings.hub_name,
    timezone: settings.timezone,
    ntp_server: settings.ntp_server,
    led_mode: ledMode(settings.led_mode),
    led_ack: Boolean(settings.led_ack),
  };
}

/** What a save sends: the fields that differ from what the Hub stored, as it stores them. */
export function formChanges(form: HubForm, saved: HubSettings): HubSettingsChange {
  const next: HubForm = {
    ...form,
    hub_name: form.hub_name.trim(),
    ntp_server: form.ntp_server.trim(),
  };
  const stored = hubForm(saved);
  const change: HubSettingsChange = {};
  for (const field of Object.keys(next) as HubFormField[]) {
    if (next[field] !== stored[field]) Object.assign(change, { [field]: next[field] });
  }
  return change;
}

/** The Hub cuts a longer value at its buffer size (config_store.h): bytes, not characters. */
const MAX_NAME_BYTES = 63;
const MAX_NTP_BYTES = 127;
// A host name, an IPv4 or an IPv6 address.
const NTP_SERVER = /^[A-Za-z0-9.:[\]-]*$/;

/** The problem of each field the Hub would refuse or cut, as a message key. */
export function formErrors(form: HubForm): Partial<Record<HubFormField, MessageKey>> {
  const errors: Partial<Record<HubFormField, MessageKey>> = {};
  const name = form.hub_name.trim();
  if (!name) errors.hub_name = 'hub_page.name_empty';
  else if (byteLength(name) > MAX_NAME_BYTES) errors.hub_name = 'hub_page.name_long';
  const ntp = form.ntp_server.trim();
  if (!NTP_SERVER.test(ntp) || byteLength(ntp) > MAX_NTP_BYTES) {
    errors.ntp_server = 'hub_page.ntp_invalid';
  }
  return errors;
}
