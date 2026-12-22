import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { BtRemoteMap, BtRemoteStatus } from '../../../lib/services/types';
import { hasAddress } from '../bluetooth/bt-model';

/** The remote the Hub is pinned to: the status's, else the one the map file names. */
export function pinnedAddress(status: BtRemoteStatus | null, map: BtRemoteMap | null): string {
  const addr = status?.bdaddr ?? map?.remote?.bdaddr;
  return hasAddress(addr) ? addr : '';
}

export type RemoteLink = 'connected' | 'paired' | 'none';

export function remoteLink(status: BtRemoteStatus | null, pinned: string): RemoteLink {
  if (status?.remote?.connected) return 'connected';
  return pinned ? 'paired' : 'none';
}

const STATES: Readonly<Record<string, MessageKey>> = {
  ready: 'b25.state_ready',
  standby: 'b25.state_standby',
  connecting: 'b25.state_connecting',
  scanning: 'b25.state_scanning',
  idle: 'b25.state_idle',
  stopped: 'b25.state_stopped',
};

/** The words for the states `hub_btstack` writes; another one is shown as it comes. */
export function stateKey(state: string | undefined): MessageKey | undefined {
  return state ? STATES[state] : undefined;
}

export interface FoundRemote {
  readonly addr: string;
  readonly name: string;
  readonly rssi?: number;
}

/** The remotes of the last scan with an address, strongest signal first. */
export function foundRemotes(status: BtRemoteStatus | null): FoundRemote[] {
  return (status?.devices ?? [])
    .map((device) => ({
      addr: device.bdaddr || device.addr || '',
      name: device.name ?? '',
      rssi: device.rssi,
    }))
    .filter((device) => hasAddress(device.addr))
    .sort((a, b) => (b.rssi ?? -999) - (a.rssi ?? -999));
}
