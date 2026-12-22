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
  /** Empty: the official source of the Hub's platform. */
  update_repo: string;
  /** The Hub's own daily update check; on when the Hub does not report it (an older Hub). */
  auto_update_check: boolean;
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

// The v3 releases' source: the Hub reads it as its official one (HARMONY_OTA_V3_URL, ota_source.h).
const V3_SOURCE = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota';
const FORMER_PREFIX = 'https://raw.githubusercontent.com/iranl/harmony-ng/';
const OFFICIAL_PREFIX = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/';

/**
 * A source as the Hub reads it (`ota_source_normalize`): no trailing slash or `/bin/mips`; the
 * official one, by its address or the v3 one, as empty.
 */
export function normalizeSource(source: string, defaultSource: string): string {
  let clean = source
    .trim()
    .replace(/\/+$/, '')
    .replace(/\/bin\/mips$/, '')
    .replace(/\/+$/, '');
  if (clean.startsWith(FORMER_PREFIX)) {
    clean = OFFICIAL_PREFIX + clean.slice(FORMER_PREFIX.length);
  }
  const normalizedDefault = defaultSource.startsWith(FORMER_PREFIX)
    ? OFFICIAL_PREFIX + defaultSource.slice(FORMER_PREFIX.length)
    : defaultSource;
  return clean === normalizedDefault || clean === V3_SOURCE ? '' : clean;
}

export function hubForm(settings: HubSettings): HubForm {
  return {
    hub_name: settings.hub_name,
    timezone: settings.timezone,
    ntp_server: settings.ntp_server,
    led_mode: ledMode(settings.led_mode),
    led_ack: Boolean(settings.led_ack),
    update_repo: normalizeSource(settings.update_repo, settings.update_repo_default),
    auto_update_check: settings.auto_update_check !== false,
  };
}

/** What a save sends: the fields that differ from what the Hub stored, as it stores them. */
export function formChanges(form: HubForm, saved: HubSettings): HubSettingsChange {
  const next: HubForm = {
    ...form,
    hub_name: form.hub_name.trim(),
    ntp_server: form.ntp_server.trim(),
    update_repo: normalizeSource(form.update_repo, saved.update_repo_default),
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
const MAX_SOURCE_BYTES = 255;
// A host name, an IPv4 or an IPv6 address.
const NTP_SERVER = /^[A-Za-z0-9.:[\]-]*$/;
// What the Hub takes (`ota_source_url_ok`): an http(s) URL of letters, digits and - _ . / : @ ~.
const SOURCE_URL = /^https?:\/\/[A-Za-z0-9._~@:-]+(\/[A-Za-z0-9._~@:/-]*)?$/;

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
  const source = form.update_repo.trim();
  if (source && (!SOURCE_URL.test(source) || byteLength(source) > MAX_SOURCE_BYTES)) {
    errors.update_repo = 'hub_page.source_invalid';
  }
  return errors;
}
