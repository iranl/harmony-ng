import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { HubSettings } from '../../../lib/services/types';
import { byteLength } from '../../../lib/util/text';

/**
 * The update source and the daily check, which the Updates screen edits (docs/API.md 1.9). The
 * source saves with its own button: Check and Install use the stored one.
 */
export interface SourceForm {
  /** Empty: the official source of the Hub's platform. */
  update_repo: string;
  /** The Hub's own daily update check; on when the Hub does not report it (an older Hub). */
  auto_update_check: boolean;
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

export function sourceForm(settings: HubSettings): SourceForm {
  return {
    update_repo: normalizeSource(settings.update_repo, settings.update_repo_default),
    auto_update_check: settings.auto_update_check !== false,
  };
}

const MAX_SOURCE_BYTES = 255;
// What the Hub takes (`ota_source_url_ok`): an http(s) URL of letters, digits and - _ . / : @ ~.
const SOURCE_URL = /^https?:\/\/[A-Za-z0-9._~@:-]+(\/[A-Za-z0-9._~@:/-]*)?$/;

/** The source the Hub would refuse or cut, as a message key. */
export function sourceError(source: string): MessageKey | undefined {
  const clean = source.trim();
  if (clean && (!SOURCE_URL.test(clean) || byteLength(clean) > MAX_SOURCE_BYTES)) {
    return 'hub_page.source_invalid';
  }
  return undefined;
}

/** The source as the Hub stores it, when it differs from the stored one; else nothing to send. */
export function sourceChange(source: string, saved: HubSettings): string | null {
  const next = normalizeSource(source, saved.update_repo_default);
  return next === sourceForm(saved).update_repo ? null : next;
}
