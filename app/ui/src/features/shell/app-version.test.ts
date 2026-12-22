import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../lib/services/http';
import { readRequiredAppVersion, requiredAppVersion } from './app-version';

const health = { status: 'ok', service: 'hub_daemon', version: '4.1.0', min_app_version: '4.1.0' };

describe('app version', () => {
  it('names the version the Hub asks for when this app is older, by numbers', () => {
    expect(requiredAppVersion(health, '4.0.9')).toBe('4.1.0');
    expect(requiredAppVersion(health, '4.1.0')).toBeNull();
    expect(requiredAppVersion(health, '4.10.0')).toBeNull();
    expect(requiredAppVersion({ ...health, min_app_version: 'v4.1.0' }, '4.0.0')).toBe('v4.1.0');
    expect(requiredAppVersion({ ...health, min_app_version: 'v1.3.0' }, '4.0.0')).toBeNull();
    expect(requiredAppVersion({ status: 'ok', service: 'hub_daemon' }, '0.1.0')).toBeNull();
  });

  it('reads /health without credentials and with a short wait', async () => {
    const get = vi.fn(async () => health);

    expect(await readRequiredAppVersion({ get } as unknown as HubHttpClient, '4.0.0')).toBe(
      '4.1.0',
    );
    expect(get).toHaveBeenCalledWith('/health', { auth: false, timeoutMs: 5000 });
  });
});
