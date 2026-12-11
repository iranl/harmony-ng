/**
 * The Add remote flows (docs/UI_DESIGN.md, Settings, Remotes): the Hub calls each kind of remote
 * needs, and pure functions that read where a flow stands from the Hub's status. The screen
 * polls the status while a flow runs and shows what these functions return.
 *
 * - `harmony`: a Harmony touchscreen remote (Elite, Ultimate), Companion or Smart Control, over
 *   the Hub's RF radio: `POST /api/rf/pair` opens a 30 s window (docs/API.md 7).
 * - `ble`: a Bluetooth LE remote such as the Homatics B25: scan, then pin one (docs/API.md 6.6).
 * - `bd`: a Sony PlayStation 3 BD Remote, registered to the Hub's bridge, which sends its keys to
 *   the PS3 host: `POST /api/bt-bd-remote` (docs/API.md 6.1).
 */
import type {
  BleRemoteFound,
  BleRemoteStatus,
  BtStatus,
  RfSlot,
  RfStatus,
} from '../../lib/services/types';

export type RemoteKind = 'harmony' | 'ble' | 'bd';

/** How often the screen reads the status while a flow runs. */
export const POLL_MS = 1500;
/** The Hub's first status after a start can predate it: until then a flow counts as starting. */
export const START_GRACE_MS = 3000;
/** The RF window lasts 30 s; a little more covers the status that reports its end. */
export const RF_WINDOW_MS = 35000;
/** A BD Remote search lasts about 10 s. */
export const BD_SEARCH_MS = 20000;
/** A BLE scan lasts 8 s. */
export const BLE_SCAN_MS = 12000;
/** How long a pinned BLE remote gets to connect. */
export const BLE_PAIR_MS = 30000;

/** The part of the Hub HTTP client the flows use. */
export interface AddRemoteHttp {
  get<T>(path: string, options?: { timeoutMs?: number }): Promise<T>;
  post<T>(path: string, body?: unknown): Promise<T>;
}

export interface AddRemoteApi {
  btStatus(): Promise<BtStatus>;
  rfStatus(): Promise<RfStatus>;
  bleStatus(): Promise<BleRemoteStatus>;
  startHarmony(): Promise<void>;
  stopHarmony(): Promise<void>;
  startBleScan(): Promise<void>;
  pairBle(addr: string): Promise<void>;
  startBd(): Promise<void>;
  forgetBd(): Promise<void>;
}

export function createAddRemoteApi(http: AddRemoteHttp): AddRemoteApi {
  return {
    btStatus: () => http.get<BtStatus>('/api/bt-status'),
    rfStatus: () => http.get<RfStatus>('/api/rf/status'),
    bleStatus: () => http.get<BleRemoteStatus>('/api/remote-status'),
    startHarmony: async () => void (await http.post('/api/rf/pair')),
    stopHarmony: async () => void (await http.post('/api/rf/stop-pair')),
    startBleScan: async () => void (await http.post('/api/remote-scan')),
    pairBle: async (addr) => void (await http.post('/api/remote-pair', { bdaddr: addr })),
    startBd: async () => void (await http.post('/api/bt-bd-remote', { action: 'pair' })),
    forgetBd: async () => void (await http.post('/api/bt-bd-remote', { action: 'forget' })),
  };
}

// --- Harmony RF remote -------------------------------------------------------------------------

export type HarmonyPhase =
  | { readonly kind: 'waiting' }
  | { readonly kind: 'paired'; readonly slot: RfSlot }
  | { readonly kind: 'ended' };

/** The slots that hold a remote, to compare with the ones after the window. */
export function activeSlots(status: RfStatus | null): number[] {
  return (status?.slots ?? []).filter((slot) => slot.active).map((slot) => slot.slot);
}

/**
 * Where an RF pairing stands, `elapsed` ms after the window opened: a slot that holds a remote
 * now and held none before is the new remote. The window is over when the Hub says so (after the
 * start grace) or its time is up.
 */
export function harmonyPhase(
  status: RfStatus | null,
  before: readonly number[],
  elapsed: number,
): HarmonyPhase {
  const added = (status?.slots ?? []).find((slot) => slot.active && !before.includes(slot.slot));
  if (added) return { kind: 'paired', slot: added };
  const closed = elapsed >= START_GRACE_MS && status !== null && status.pairing_active === false;
  if (closed || elapsed >= RF_WINDOW_MS) return { kind: 'ended' };
  return { kind: 'waiting' };
}

/** The name a paired Harmony remote is shown with. */
export function slotLabel(slot: RfSlot): string {
  return slot.model_name || slot.name || slot.model || '';
}

// --- Sony BD Remote bridge ---------------------------------------------------------------------

export type BdPhase =
  | { readonly kind: 'searching' }
  | { readonly kind: 'registered'; readonly addr: string }
  | { readonly kind: 'not_found' };

/** True when the Hub has a PlayStation 3 host the bridge can send keys to. */
export function hasPs3Host(status: BtStatus | null): boolean {
  return (status?.hosts ?? []).some((host) => host.profile === 'ps3' && host.paired !== false);
}

/** The BD Remote registered to the bridge, `""` for none. */
export function bdAddress(status: BtStatus | null): string {
  return status?.bd_remote?.addr ?? '';
}

/**
 * Where a BD Remote registration stands, `elapsed` ms after it started; `before` is the remote
 * registered when it started. The Hub keeps the old address when a search finds nothing, so a
 * search for the same remote again counts as registered only while that remote is connected,
 * which it is right after the Hub registers it.
 */
export function bdPhase(status: BtStatus | null, before: string, elapsed: number): BdPhase {
  const bd = status?.bd_remote;
  const running = bd?.pairing === true || elapsed < START_GRACE_MS;
  if (running && elapsed < BD_SEARCH_MS) return { kind: 'searching' };
  const addr = bd?.addr ?? '';
  if (addr && (addr.toUpperCase() !== before.toUpperCase() || bd?.connected)) {
    return { kind: 'registered', addr };
  }
  return { kind: 'not_found' };
}

// --- Bluetooth LE remote -----------------------------------------------------------------------

export type BlePhase =
  | { readonly kind: 'scanning'; readonly found: readonly BleRemoteFound[] }
  | { readonly kind: 'found'; readonly found: readonly BleRemoteFound[] }
  | { readonly kind: 'none' };

/** The remotes a scan found, without repeats; a remote's address is `addr` or `bdaddr`. */
export function bleFound(status: BleRemoteStatus | null): BleRemoteFound[] {
  const seen = new Set<string>();
  const found: BleRemoteFound[] = [];
  for (const device of status?.devices ?? []) {
    const addr = (device.addr || device.bdaddr || '').toUpperCase();
    if (!addr || seen.has(addr)) continue;
    seen.add(addr);
    found.push({ ...device, addr });
  }
  return found;
}

/** Where a BLE scan stands, `elapsed` ms after it started. */
export function blePhase(status: BleRemoteStatus | null, elapsed: number): BlePhase {
  const found = bleFound(status);
  const running = (status?.scanning === true || elapsed < START_GRACE_MS) && elapsed < BLE_SCAN_MS;
  if (running) return { kind: 'scanning', found };
  return found.length > 0 ? { kind: 'found', found } : { kind: 'none' };
}

/** True once the pinned BLE remote is connected. */
export function bleConnected(status: BleRemoteStatus | null, addr: string): boolean {
  const remote = status?.remote;
  const pinned = (remote?.addr || status?.bdaddr || '').toUpperCase();
  return remote?.connected === true && pinned === addr.toUpperCase();
}
