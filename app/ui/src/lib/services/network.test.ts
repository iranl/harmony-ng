import { describe, expect, it } from 'vitest';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  forgetWifi,
  getNetworkStatus,
  saveEthernet,
  saveWifi,
  scanWifi,
  setWifiCountry,
  testWifi,
} from './network';

describe('network requests', () => {
  it('reads and writes the routes of docs/API.md 1.5, 8.2 and 8.3', async () => {
    const http = mockHubHttp(
      async () => ({}),
      async () => ({}),
    );
    const wifi = { ssid: 'HomeNet', password: '', open: false, hidden: false, keep_password: true };
    await getNetworkStatus(http);
    await scanWifi(http);
    await testWifi(http, wifi);
    await saveWifi(http, { ...wifi, apply: 'apply' });
    await forgetWifi(http, 'OldNet');
    await setWifiCountry(http, 'DE');
    await saveEthernet(http, {
      eth_enabled: true,
      eth_fallback_wifi: true,
      eth_mode: 'dhcp',
      eth_ip: '',
      eth_netmask: '255.255.255.0',
      eth_gateway: '',
      eth_dns: '',
    });

    expect(http.get.mock.calls).toEqual([
      ['/api/network-status'],
      ['/api/wifi-scan', { timeoutMs: 30_000 }],
    ]);
    expect(http.post.mock.calls).toEqual([
      ['/api/wifi-test', wifi, { timeoutMs: 30_000 }],
      ['/api/wifi-save', { ...wifi, apply: 'apply' }, { timeoutMs: 30_000 }],
      ['/api/wifi-forget', { ssid: 'OldNet' }],
      ['/api/wifi-country', { country: 'DE' }, { timeoutMs: 45_000 }],
      [
        '/api/ethernet-save',
        {
          eth_enabled: true,
          eth_fallback_wifi: true,
          eth_mode: 'dhcp',
          eth_ip: '',
          eth_netmask: '255.255.255.0',
          eth_gateway: '',
          eth_dns: '',
        },
      ],
    ]);
  });
});
