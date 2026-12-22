import type { HubSettings } from '../../lib/services/types';

/** `GET /api/settings`, docs/API.md 1.9. Placeholder name only. */
export const hubSettingsFixture = {
  ok: true,
  hub_name: 'Test Hub',
  dry_run: false,
  ntp_server: '',
  timezone: 'Europe/Amsterdam',
  led_mode: 'green',
  led_ack: false,
  mdns_enabled: true,
  legacy_enabled: false,
  update_repo: '',
  update_repo_default: 'https://example.com/ota',
} satisfies HubSettings;
