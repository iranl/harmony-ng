import type { SelectOption } from '../../../lib/components/SelectField.svelte';
import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type {
  EthernetConfig,
  EthernetSaveRequest,
  NetworkStatus,
  WifiRequest,
} from '../../../lib/services/types';
import { HUB_PORT } from '../../../lib/services/hubUrl';
import { byteLength } from '../../../lib/util/text';

/** How a network form is saved (docs/UI_INVENTORY.md 13.05): stored, applied now, or by a restart. */
export type ApplyMode = 'save' | 'apply' | 'reboot';

/** The Ethernet and IP settings as the page edits them (docs/API.md 8.3). */
export interface EthernetForm {
  mode: 'dhcp' | 'static';
  ip: string;
  netmask: string;
  gateway: string;
  dns: string;
  /** Null when the Hub does not report the switch: it is then not sent, so it keeps its value. */
  usbWifiSetup: boolean | null;
  usbWifiAdapter: boolean | null;
}

export type EthernetField = 'ip' | 'netmask' | 'gateway' | 'dns';

const DEFAULT_NETMASK = '255.255.255.0';

export function ethernetForm(config: EthernetConfig | undefined): EthernetForm {
  return {
    mode: config?.eth_mode === 'static' ? 'static' : 'dhcp',
    ip: config?.eth_ip ?? '',
    netmask: config?.eth_netmask || DEFAULT_NETMASK,
    gateway: config?.eth_gateway ?? '',
    dns: config?.eth_dns ?? '',
    usbWifiSetup: typeof config?.usb_wifi_setup === 'boolean' ? config.usb_wifi_setup : null,
    usbWifiAdapter: typeof config?.usb_wifi_adapter === 'boolean' ? config.usb_wifi_adapter : null,
  };
}

export function ethernetDirty(form: EthernetForm, saved: EthernetForm): boolean {
  return (Object.keys(form) as (keyof EthernetForm)[]).some((key) =>
    typeof form[key] === 'string'
      ? (form[key] as string).trim() !== saved[key]
      : form[key] !== saved[key],
  );
}

/**
 * What a save sends. The Hub rewrites the whole file and gives a field left out its default, so
 * every field goes, with the two switches it did not report left out (they then keep their value),
 * and the on switches the page does not show kept on as the legacy UI sends them.
 */
export function ethernetRequest(form: EthernetForm, apply: boolean): EthernetSaveRequest {
  return {
    eth_enabled: true,
    eth_fallback_wifi: true,
    eth_mode: form.mode,
    eth_ip: form.ip.trim(),
    eth_netmask: form.netmask.trim(),
    eth_gateway: form.gateway.trim(),
    eth_dns: form.dns.trim(),
    ...(form.usbWifiSetup !== null && { usb_wifi_setup: form.usbWifiSetup }),
    ...(form.usbWifiAdapter !== null && { usb_wifi_adapter: form.usbWifiAdapter }),
    ...(apply && { apply: 'apply' as const }),
  };
}

const IPV4 = /^(25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)(\.(25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)){3}$/;

/** The address as a 32-bit number, or null when it is not a dotted IPv4 address. */
export function parseIpv4(text: string): number | null {
  if (!IPV4.test(text)) return null;
  return text.split('.').reduce((value, part) => value * 256 + Number(part), 0);
}

/**
 * The problem of each static field, as the Hub checks them (`static_address_error`,
 * payload/source/http_api_network.c): a static address goes to Ethernet and Wi-Fi at once, and
 * one that cannot work would cut the Hub off. DHCP mode sends the fields as they are.
 */
export function ethernetErrors(form: EthernetForm): Partial<Record<EthernetField, MessageKey>> {
  if (form.mode !== 'static') return {};
  const errors: Partial<Record<EthernetField, MessageKey>> = {};
  const ip = parseIpv4(form.ip.trim());
  const mask = parseIpv4(form.netmask.trim());
  // A mask is a run of ones then zeros: its complement plus one is a power of two.
  const inverse = mask === null ? 0 : 2 ** 32 - 1 - mask;
  const maskValid = mask !== null && mask !== 0 && (inverse & (inverse + 1)) === 0;
  if (ip === null) errors.ip = 'network.error_ip';
  else {
    const first = Math.floor(ip / 2 ** 24);
    if (first === 0 || first === 127 || first >= 224) errors.ip = 'network.error_ip_reserved';
  }
  if (!maskValid) errors.netmask = 'network.error_netmask';
  if (ip !== null && maskValid && !errors.ip && inverse > 1) {
    const host = ip % (inverse + 1);
    if (host === 0 || host === inverse) errors.ip = 'network.error_ip_network';
  }
  const gatewayText = form.gateway.trim();
  if (gatewayText) {
    const gateway = parseIpv4(gatewayText);
    if (gateway === null) errors.gateway = 'network.error_gateway';
    else if (
      ip !== null &&
      maskValid &&
      (Math.floor(gateway / (inverse + 1)) !== Math.floor(ip / (inverse + 1)) || gateway === ip)
    ) {
      errors.gateway = 'network.error_gateway_subnet';
    }
  }
  const dns = form.dns.trim();
  if (dns && (dns.length >= 64 || dns.split(/[ ,]+/).some((entry) => parseIpv4(entry) === null))) {
    errors.dns = 'network.error_dns';
  }
  return errors;
}

/** The Wi-Fi network as the page edits it (docs/API.md 8.2). */
export interface WifiForm {
  ssid: string;
  /** Empty: the password stored for this network is kept. */
  password: string;
  hidden: boolean;
  open: boolean;
}

export type WifiField = 'ssid' | 'password';

export function wifiDirty(form: WifiForm, savedSsid: string): boolean {
  return form.ssid !== savedSsid || form.password !== '' || form.hidden || form.open;
}

export function wifiRequest(form: WifiForm): WifiRequest {
  return {
    ssid: form.ssid,
    password: form.open ? '' : form.password,
    open: form.open,
    hidden: form.hidden,
    keep_password: !form.open && form.password === '',
  };
}

/** The countries the legacy page offers (android-app `#wifiCountrySelect`); `""` is the world. */
export const WIFI_COUNTRIES: readonly string[] =
  'AT AU BE BR CA CH CN CZ DE DK ES FI FR GB IE IT JP NL NO NZ PL PT SE US'.split(' ');

/**
 * The countries to pick from, by name in `locales`, with the stored one when the list lacks it
 * (set by another client: any 2-letter code goes, docs/API.md 8.2).
 */
export function wifiCountryOptions(
  stored: string,
  name: (code: string) => string,
  locales: string[],
): SelectOption[] {
  const codes =
    stored && !WIFI_COUNTRIES.includes(stored) ? [...WIFI_COUNTRIES, stored] : WIFI_COUNTRIES;
  return codes
    .map((code) => ({ value: code, label: `${name(code)} (${code})` }))
    .sort((a, b) => a.label.localeCompare(b.label, locales));
}

/**
 * The country a Wi-Fi request carries: a new one goes with a test or a save that applies, which
 * the Hub tries together with the network. Left out, the Hub keeps the stored one, also one set
 * by another client since the page read it. A save that only stores refuses a new country.
 */
export function wifiCountryField(
  mode: ApplyMode | 'test',
  country: string,
  stored: string | undefined,
): Pick<WifiRequest, 'country'> {
  return stored !== undefined && country !== stored && mode !== 'save' ? { country } : {};
}

// eslint-disable-next-line no-control-regex -- the Hub refuses control characters in both values
const CONTROL = /[\u0000-\u001f\u007f]/;

/** What the Hub refuses (docs/API.md 8.2, "Values"): it writes both values as typed. */
export function wifiErrors(form: WifiForm): Partial<Record<WifiField, MessageKey>> {
  const errors: Partial<Record<WifiField, MessageKey>> = {};
  if (!form.ssid) errors.ssid = 'network.error_ssid_empty';
  else if (byteLength(form.ssid) > 32 || CONTROL.test(form.ssid)) {
    errors.ssid = 'network.error_ssid';
  }
  const password = form.password;
  if (!form.open && password) {
    const rawKey = /^[0-9a-fA-F]{64}$/.test(password);
    if (CONTROL.test(password) || (!rawKey && (password.length < 8 || password.length > 63))) {
      errors.password = 'network.error_password';
    }
  }
  return errors;
}

/** A scanned network's strength, from its signal in dBm (the legacy UI's four steps). */
export type SignalLevel = 'strong' | 'good' | 'fair' | 'weak';

export function signalLevel(dbm: number): SignalLevel {
  if (dbm >= -55) return 'strong';
  if (dbm >= -68) return 'good';
  if (dbm >= -78) return 'fair';
  return 'weak';
}

export function isOpenNetwork(security: string): boolean {
  return security.toLowerCase() === 'open';
}

/** What the page says after a change that can move the Hub, with where to find it. */
export interface MoveNotice {
  message: string;
  addresses: string[];
}

/**
 * Where to find the Hub after a network change: its new static address when the save sets one,
 * and its mDNS name (docs/API.md 1.11) when discovery is on, which follows any address.
 */
export function hubAddresses(options: { ip?: string; hubId?: string; mdns: boolean }): string[] {
  const addresses: string[] = [];
  if (options.ip) addresses.push(`http://${options.ip}:${HUB_PORT}`);
  if (options.mdns && options.hubId) {
    addresses.push(`http://harmony-ng-${options.hubId}.local:${HUB_PORT}`);
  }
  return addresses;
}

/** The active link as one line: "Wi-Fi (ath0)", "Ethernet (eth0), Wi-Fi standing by". */
export function activeLink(status: NetworkStatus): { key: MessageKey; iface: string } {
  const iface = status.active_interface ?? '';
  const ethernet = status.mode === 'ethernet' || iface === status.eth_interface;
  if (status.eth_present && status.wifi_connected) {
    if (ethernet) return { key: 'network.link_ethernet_wifi_standby', iface };
    return {
      key: status.eth_carrier
        ? 'network.link_wifi_ethernet_linking'
        : 'network.link_wifi_ethernet_standby',
      iface,
    };
  }
  if (!iface) return { key: 'network.link_none', iface };
  return { key: ethernet ? 'network.link_ethernet' : 'network.link_wifi', iface };
}
