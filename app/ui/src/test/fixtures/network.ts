import type { NetworkStatus, WifiScanResponse } from '../../lib/services/types';

/** `GET /api/network-status`, docs/API.md 1.5: a Hub on Wi-Fi, no Ethernet adapter. */
export const networkStatusFixture = {
  ok: true,
  usb_host_mode: false,
  active_interface: 'ath0',
  connection_type: 'Wi-Fi',
  mode: 'wifi',
  ip: '192.0.2.10',
  netmask: '255.255.255.0',
  mac: '02:00:00:00:00:02',
  gateway: '192.0.2.1',
  eth_present: false,
  eth_onboard: false,
  eth_carrier: false,
  eth_interface: 'none',
  eth_ip: '',
  eth_mask: '',
  eth_mac: '',
  wifi_connected: true,
  wifi_interface: 'ath0',
  wifi_ip: '192.0.2.10',
  wifi_mask: '255.255.255.0',
  wifi_mac: '02:00:00:00:00:02',
  wifi_ssid: 'HomeNet',
  wifi_usb_adapter: false,
  wifi_fallbacks: ['OldNet'],
  wifi_country: '',
  config: {
    eth_enabled: true,
    eth_fallback_wifi: true,
    eth_mode: 'dhcp',
    eth_ip: '',
    eth_netmask: '255.255.255.0',
    eth_gateway: '',
    eth_dns: '',
    usb_wifi_setup: true,
    usb_wifi_adapter: false,
  },
  ifconfig: 'ath0      Link encap:Ethernet  HWaddr 02:00:00:00:00:02\n',
} satisfies NetworkStatus;

/** `GET /api/wifi-scan`, docs/API.md 8.2: strongest first, as the Hub sorts them. */
export const wifiScanFixture = {
  ok: true,
  networks: [
    {
      ssid: 'HomeNet',
      bssid: '02:00:00:00:01:01',
      signal: -45,
      channel: 1,
      frequency: 2412,
      security: 'WPA2',
      flags: '[WPA2-PSK-CCMP][ESS]',
    },
    {
      ssid: 'Guest',
      bssid: '02:00:00:00:01:02',
      signal: -80,
      channel: 6,
      frequency: 2437,
      security: 'Open',
      flags: '[ESS]',
    },
  ],
} satisfies WifiScanResponse;
