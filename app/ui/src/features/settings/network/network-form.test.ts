import { describe, expect, it } from 'vitest';
import type { NetworkStatus } from '../../../lib/services/types';
import { networkStatusFixture } from '../../../test/fixtures/network';
import {
  activeLink,
  ethernetDirty,
  ethernetErrors,
  ethernetForm,
  ethernetRequest,
  hubAddresses,
  parseIpv4,
  signalLevel,
  WIFI_COUNTRIES,
  wifiCountryField,
  wifiCountryOptions,
  wifiDirty,
  wifiErrors,
  wifiRequest,
  type EthernetForm,
} from './network-form';

const staticForm = (change: Partial<EthernetForm> = {}): EthernetForm => ({
  ...ethernetForm(networkStatusFixture.config),
  mode: 'static',
  ip: '192.168.1.50',
  netmask: '255.255.255.0',
  gateway: '192.168.1.1',
  dns: '1.1.1.1, 9.9.9.9',
  ...change,
});

describe('ethernetForm', () => {
  it('reads the stored settings, with the mask default for an empty one', () => {
    expect(ethernetForm({ usb_wifi_setup: false, eth_netmask: '' })).toEqual({
      mode: 'dhcp',
      ip: '',
      netmask: '255.255.255.0',
      gateway: '',
      dns: '',
      usbWifiSetup: false,
      usbWifiAdapter: null,
    });
  });

  it('is dirty once a field differs from what is stored, spaces aside', () => {
    const saved = ethernetForm(networkStatusFixture.config);
    expect(ethernetDirty({ ...saved }, saved)).toBe(false);
    expect(ethernetDirty({ ...saved, netmask: ' 255.255.255.0 ' }, saved)).toBe(false);
    expect(ethernetDirty({ ...saved, mode: 'static' }, saved)).toBe(true);
    expect(ethernetDirty({ ...saved, usbWifiSetup: false }, saved)).toBe(true);
  });
});

describe('ethernetRequest', () => {
  it('sends every field, and apply only when asked', () => {
    expect(ethernetRequest(staticForm({ ip: ' 192.168.1.50 ' }), true)).toEqual({
      eth_enabled: true,
      eth_fallback_wifi: true,
      eth_mode: 'static',
      eth_ip: '192.168.1.50',
      eth_netmask: '255.255.255.0',
      eth_gateway: '192.168.1.1',
      eth_dns: '1.1.1.1, 9.9.9.9',
      usb_wifi_setup: true,
      usb_wifi_adapter: false,
      apply: 'apply',
    });
    expect(ethernetRequest(staticForm(), false)).not.toHaveProperty('apply');
  });

  it('leaves out a switch the Hub did not report, so it keeps its stored value', () => {
    const request = ethernetRequest({ ...staticForm(), usbWifiAdapter: null }, false);
    expect(request).not.toHaveProperty('usb_wifi_adapter');
    expect(request.usb_wifi_setup).toBe(true);
  });
});

describe('ethernetErrors', () => {
  it('accepts a working static address, and anything in DHCP mode', () => {
    expect(ethernetErrors(staticForm())).toEqual({});
    expect(ethernetErrors(staticForm({ gateway: '', dns: '' }))).toEqual({});
    expect(ethernetErrors({ ...staticForm({ ip: 'x' }), mode: 'dhcp' })).toEqual({});
  });

  it('refuses what the Hub refuses (static_address_error)', () => {
    expect(ethernetErrors(staticForm({ ip: '192.168.1' })).ip).toBe('network.error_ip');
    expect(ethernetErrors(staticForm({ ip: '127.0.0.5' })).ip).toBe('network.error_ip_reserved');
    expect(ethernetErrors(staticForm({ ip: '224.0.0.1' })).ip).toBe('network.error_ip_reserved');
    expect(ethernetErrors(staticForm({ ip: '192.168.1.0' })).ip).toBe('network.error_ip_network');
    expect(ethernetErrors(staticForm({ ip: '192.168.1.255' })).ip).toBe('network.error_ip_network');
    expect(ethernetErrors(staticForm({ netmask: '255.0.255.0' })).netmask).toBe(
      'network.error_netmask',
    );
    expect(ethernetErrors(staticForm({ netmask: '0.0.0.0' })).netmask).toBe(
      'network.error_netmask',
    );
    expect(ethernetErrors(staticForm({ gateway: '10.0.0.1' })).gateway).toBe(
      'network.error_gateway_subnet',
    );
    expect(ethernetErrors(staticForm({ gateway: '192.168.1.50' })).gateway).toBe(
      'network.error_gateway_subnet',
    );
    expect(ethernetErrors(staticForm({ gateway: 'router' })).gateway).toBe('network.error_gateway');
    expect(ethernetErrors(staticForm({ dns: '1.1.1.1;8.8.8.8' })).dns).toBe('network.error_dns');
  });

  it('takes a /31 or /32 address, which has no network or broadcast address', () => {
    expect(ethernetErrors(staticForm({ netmask: '255.255.255.255', gateway: '' }))).toEqual({});
  });
});

describe('parseIpv4', () => {
  it('reads dotted quads only', () => {
    expect(parseIpv4('192.168.1.50')).toBe(0xc0a80132);
    expect(parseIpv4('256.1.1.1')).toBeNull();
    expect(parseIpv4('01.1.1.1')).toBeNull();
  });
});

describe('Wi-Fi form', () => {
  it('keeps the stored password when none is typed, never for an open network', () => {
    const form = { ssid: 'HomeNet', password: '', hidden: true, open: false };
    expect(wifiRequest(form)).toEqual({
      ssid: 'HomeNet',
      password: '',
      open: false,
      hidden: true,
      keep_password: true,
    });
    expect(wifiRequest({ ...form, password: 'secret12', open: true })).toMatchObject({
      password: '',
      keep_password: false,
    });
  });

  it('refuses what the Hub refuses', () => {
    const form = { ssid: 'HomeNet', password: '', hidden: false, open: false };
    expect(wifiErrors(form)).toEqual({});
    expect(wifiErrors({ ...form, ssid: '' }).ssid).toBe('network.error_ssid_empty');
    expect(wifiErrors({ ...form, ssid: 'é'.repeat(17) }).ssid).toBe('network.error_ssid');
    expect(wifiErrors({ ...form, password: 'short' }).password).toBe('network.error_password');
    expect(wifiErrors({ ...form, password: 'a'.repeat(64) })).toEqual({});
    expect(wifiErrors({ ...form, password: 'g'.repeat(64) }).password).toBe(
      'network.error_password',
    );
    expect(wifiErrors({ ...form, password: 'short', open: true })).toEqual({});
  });

  it('is dirty when anything is typed or the network differs', () => {
    const form = { ssid: 'HomeNet', password: '', hidden: false, open: false };
    expect(wifiDirty(form, 'HomeNet')).toBe(false);
    expect(wifiDirty({ ...form, ssid: 'Other' }, 'HomeNet')).toBe(true);
    expect(wifiDirty({ ...form, password: 'secret12' }, 'HomeNet')).toBe(true);
  });
});

describe('Wi-Fi country', () => {
  // Sorted by name, not by code: the United States come first under this name.
  const name = (code: string) => ({ US: 'America', IL: 'Israel' })[code] ?? `Z${code}`;

  it('lists the countries by name, with a stored one the list lacks', () => {
    const options = wifiCountryOptions('', name, ['en']);
    expect(options).toHaveLength(WIFI_COUNTRIES.length);
    expect(options.slice(0, 2)).toEqual([
      { value: 'US', label: 'America (US)' },
      { value: 'AT', label: 'ZAT (AT)' },
    ]);
    const withStored = wifiCountryOptions('IL', name, ['en']);
    expect(withStored).toHaveLength(WIFI_COUNTRIES.length + 1);
    expect(withStored[1]).toEqual({ value: 'IL', label: 'Israel (IL)' });
    expect(wifiCountryOptions('DE', name, ['en'])).toHaveLength(WIFI_COUNTRIES.length);
  });

  it('sends a new country with a test or an applying save, never with a store-only save', () => {
    expect(wifiCountryField('apply', 'DE', '')).toEqual({ country: 'DE' });
    expect(wifiCountryField('reboot', '', 'DE')).toEqual({ country: '' });
    expect(wifiCountryField('test', 'DE', 'US')).toEqual({ country: 'DE' });
    expect(wifiCountryField('save', 'DE', '')).toEqual({});
    // Unchanged, or a Hub without the setting: the Hub keeps what it has.
    expect(wifiCountryField('apply', 'DE', 'DE')).toEqual({});
    expect(wifiCountryField('apply', '', undefined)).toEqual({});
  });
});

describe('signalLevel', () => {
  it('has the legacy UI’s four steps', () => {
    expect([-45, -55, -60, -70, -79].map(signalLevel)).toEqual([
      'strong',
      'strong',
      'good',
      'fair',
      'weak',
    ]);
  });
});

describe('hubAddresses', () => {
  it('lists the new address, then the mDNS name when discovery is on', () => {
    expect(hubAddresses({ ip: '192.168.1.50', hubId: '123-456', mdns: true })).toEqual([
      'http://192.168.1.50:8089',
      'http://harmony-ng-123-456.local:8089',
    ]);
    expect(hubAddresses({ hubId: '123-456', mdns: false })).toEqual([]);
  });
});

describe('activeLink', () => {
  const status = (change: Partial<NetworkStatus>): NetworkStatus => ({
    ...networkStatusFixture,
    ...change,
  });

  it('names the interface in use and the one standing by', () => {
    expect(activeLink(status({}))).toEqual({ key: 'network.link_wifi', iface: 'ath0' });
    const dual = { eth_present: true, eth_interface: 'eth0', wifi_connected: true };
    expect(activeLink(status({ ...dual, mode: 'ethernet', active_interface: 'eth0' }))).toEqual({
      key: 'network.link_ethernet_wifi_standby',
      iface: 'eth0',
    });
    expect(activeLink(status({ ...dual, eth_carrier: true })).key).toBe(
      'network.link_wifi_ethernet_linking',
    );
    expect(activeLink(status({ active_interface: '' })).key).toBe('network.link_none');
  });
});
