import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { deviceTransports } from '../../../lib/services/devices';
import {
  BT_PAGES,
  type BtHost,
  type BtPage,
  type BtStatus,
  type Device,
} from '../../../lib/services/types';

/** `hub_btstack` writes an unset address as zeros. */
export function hasAddress(addr: string | null | undefined): addr is string {
  return Boolean(addr) && addr !== '00:00:00:00:00:00';
}

/** Whether two Bluetooth addresses are the same, case ignored; an absent one is no address. */
export const sameAddress = (a: string | undefined, b: string) =>
  a?.toUpperCase() === b.toUpperCase();

/** The devices whose keys go to the host: linked by `bdaddr`, or `btHost` in older files. */
export function linkedDevices(addr: string, devices: readonly Device[]): Device[] {
  return devices.filter((device) => sameAddress(device.bdaddr ?? device.btHost, addr));
}

/** Whether the Hub is connected to the host at `addr` now. */
export function hostConnected(status: BtStatus | null, addr: string): boolean {
  if (!status || !hasAddress(addr)) return false;
  const host = status.hosts.find((each) => sameAddress(each.addr, addr));
  return (
    Boolean(host?.connected) ||
    (status.host?.connected === true && sameAddress(status.host.addr, addr))
  );
}

export type HostState = 'connected' | 'paired' | 'no_key';

/** `paired` false: the host is only named in `devices.json`, the Hub has no link key for it. */
export function hostState(host: BtHost): HostState {
  if (host.connected) return 'connected';
  return host.paired === false ? 'no_key' : 'paired';
}

/** The keyboard link of docs/UI_DESIGN.md 9: connected, pairing or not connected. */
export function linkState(status: BtStatus | null): 'connected' | 'pairing' | 'disconnected' {
  if (status?.host?.connected) return 'connected';
  return status?.pairing || status?.host?.pairing ? 'pairing' : 'disconnected';
}

/** The pages a keyboard host gets now; a host that reports none gets every page. */
export function hostPages(host: BtHost): BtPage[] {
  return host.pages ? BT_PAGES.filter((page) => host.pages!.includes(page)) : [...BT_PAGES];
}

/** The pages the host paired with: another one needs a new pairing (docs/API.md 6.3). */
export function allowedPages(host: BtHost): BtPage[] {
  const paired = host.paired_pages ?? [];
  return paired.length ? BT_PAGES.filter((page) => paired.includes(page)) : [...BT_PAGES];
}

export function canReceiveTyping(host: BtHost | undefined): boolean {
  return (
    host?.paired === true &&
    host.profile === 'keyboard' &&
    hostPages(host).includes('keyboard') &&
    allowedPages(host).includes('keyboard')
  );
}

export function samePages(a: readonly BtPage[], b: readonly BtPage[]): boolean {
  return BT_PAGES.every((page) => a.includes(page) === b.includes(page));
}

/** Adds or removes a page, keeping the Hub's order. */
export function togglePage(pages: readonly BtPage[], page: BtPage, on: boolean): BtPage[] {
  return BT_PAGES.filter((each) => (each === page ? on : pages.includes(each)));
}

/** The code a host shows, typed with or without spaces; null when it is not 1 to 16 digits. */
export function parsePin(text: string): string | null {
  const code = text.replace(/\s+/g, '');
  return /^\d{1,16}$/.test(code) ? code : null;
}

/** Bluetooth devices first: those are the ones a host pairing is usually for. */
export function pairingTargets(devices: readonly Device[]): {
  bluetooth: Device[];
  other: Device[];
} {
  const bluetooth = devices.filter((device) => deviceTransports(device).includes('bluetooth'));
  return { bluetooth, other: devices.filter((device) => !bluetooth.includes(device)) };
}

/** One line of the diagnostics log, translated when it is shown. */
export interface BtLogEvent {
  readonly key: MessageKey;
  readonly params?: Readonly<Record<string, string>>;
}

const hostLabel = (host: BtHost) => host.name || host.addr;

/**
 * What changed between two statuses, as lines of the diagnostics log. Only names and addresses
 * are kept, which the page shows anyway: never a PIN.
 */
export function statusChanges(before: BtStatus | null, after: BtStatus): BtLogEvent[] {
  if (!before) return [];
  const events: BtLogEvent[] = [];
  if (before.running !== after.running) {
    events.push({ key: after.running ? 'bt.log_started' : 'bt.log_stopped' });
  }
  if (before.pairing !== after.pairing) {
    events.push({ key: after.pairing ? 'bt.log_pairing_on' : 'bt.log_pairing_off' });
  }
  for (const host of after.hosts) {
    const was = before.hosts.find((each) => each.addr === host.addr);
    const name = hostLabel(host);
    if (!was) events.push({ key: 'bt.log_host_added', params: { name } });
    if (Boolean(was?.connected) !== host.connected) {
      events.push({
        key: host.connected ? 'bt.log_host_connected' : 'bt.log_host_disconnected',
        params: { name },
      });
    }
  }
  for (const host of before.hosts) {
    if (!after.hosts.some((each) => each.addr === host.addr)) {
      events.push({ key: 'bt.log_host_removed', params: { name: hostLabel(host) } });
    }
  }
  const pin = after.pin;
  if (pin && pin.state !== (before.pin?.state ?? 'none')) {
    const name = pin.name || pin.addr;
    if (pin.state === 'waiting') events.push({ key: 'bt.log_pin_waiting', params: { name } });
    if (pin.state === 'required') {
      events.push({
        key: pin.reason === 'wrong_pin' ? 'bt.log_pin_wrong' : 'bt.log_pin_refused',
        params: { name },
      });
    }
  }
  const remote = Boolean(after.remote?.connected);
  if (Boolean(before.remote?.connected) !== remote) {
    events.push({ key: remote ? 'bt.log_remote_connected' : 'bt.log_remote_disconnected' });
  }
  return events;
}
