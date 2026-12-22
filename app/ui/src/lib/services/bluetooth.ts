import type { HubStore } from './hub.svelte';
import { HubError, type HubHttpClient } from './http';
import type {
  BtAdaptersConfig,
  BtAdaptersInfo,
  BtHost,
  BtPage,
  BtPairingRequest,
  BtStatus,
} from './types';
import { HubWsError } from './wsRequests';

/**
 * The Hub as a Bluetooth keyboard (docs/API.md 6.1 to 6.5a): `hub_btstack`'s status, pairing mode
 * with its PIN, and the hosts it paired with. The status is also pushed as `bt_status` (10.11).
 */
export type BluetoothHttp = Pick<HubHttpClient, 'get' | 'post'>;

export function getBtStatus(http: BluetoothHttp): Promise<BtStatus> {
  return http.get<BtStatus>('/api/bt-status');
}

/** The Bluetooth adapters, their jobs and what the kernel has (docs/API.md 6.10). */
export function getBtAdapters(http: BluetoothHttp): Promise<BtAdaptersInfo> {
  return http.get<BtAdaptersInfo>('/api/bt/adapters');
}

/** Saves `bt_adapters.json` (admin); every `hub_btstack` restarts with it (docs/API.md 6.10). */
export function saveBtAdapters(http: BluetoothHttp, config: BtAdaptersConfig): Promise<unknown> {
  return http.post('/api/bt/adapters', config);
}

/** Turns pairing mode on for 180 s; it disconnects the connected hosts (6.2). */
export function startBtPairing(http: BluetoothHttp, request: BtPairingRequest): Promise<unknown> {
  return http.post('/api/bt-pairing', { enable: true, ...request });
}

export function stopBtPairing(http: BluetoothHttp): Promise<unknown> {
  return http.post('/api/bt-pairing', { enable: false });
}

/** The code the host shows while it waits (6.2a): 1 to 16 digits, sent as a string. */
export function sendBtPin(http: BluetoothHttp, pin: string): Promise<unknown> {
  return http.post('/api/bt-pairing-pin', { pin });
}

/** Rejects the held PIN request; the host has to start its pairing again. */
export function cancelBtPin(http: BluetoothHttp): Promise<unknown> {
  return http.post('/api/bt-pairing-pin', { cancel: true });
}

/** Connects a paired host; `pages` changes the pages it gets from now on (6.3). */
export function connectBtHost(
  http: BluetoothHttp,
  addr: string,
  pages?: readonly BtPage[],
): Promise<unknown> {
  return http.post('/api/bt-connect', { bdaddr: addr, ...(pages && { pages }) });
}

/** Disconnects one host, or every connected host without an address (6.4). */
export function disconnectBtHost(http: BluetoothHttp, addr?: string): Promise<unknown> {
  return http.post('/api/bt-disconnect', addr ? { bdaddr: addr } : {});
}

/** Links a device to a host; an empty address removes the device's link (6.5). */
export function linkBtDevice(
  http: BluetoothHttp,
  deviceId: string,
  addr: string,
): Promise<unknown> {
  return http.post('/api/bt-link-device', { deviceId, bdaddr: addr });
}

/** Deletes the host's pairing and the links of its devices (6.5a). Admin only. */
export function forgetBtHost(http: BluetoothHttp, addr: string): Promise<unknown> {
  return http.post('/api/bt-forget-host', { addr });
}

/**
 * Has the Hub connect to a host again, waiting `delay` seconds first and trying for `duration`
 * seconds (docs/API.md 1.9, `POST /api/bt/reconnect`), as a device's trigger command does.
 */
export function reconnectBtHost(
  http: BluetoothHttp,
  addr: string,
  { duration, delay }: { duration: number; delay: number },
): Promise<unknown> {
  return http.post('/api/bt/reconnect', { target: addr, duration, delay });
}

/** The socket the keys, the text and the mouse go out on: they have no REST route of their own. */
export type BtSocket = Pick<HubStore, 'sendAction'>;

/** The socket, and the pushed `bt_status` that says whether the target host is connected. */
export type BtHub = BtSocket & Pick<HubStore, 'btStatus'>;

/**
 * Where a host stands for the keys sent to it: `stopped` when `hub_btstack` is not running (the
 * Hub refuses every report), `unknown` before the first status. The Hub's ack only says that it
 * passed the report on, so a host that is not connected never shows as a failure (docs/API.md
 * 10.7): only this tells.
 */
export type BtHostState = 'unknown' | 'stopped' | 'connected' | 'disconnected';

/**
 * The host a device's reports go to: its own address, or else the Hub's default host, the
 * status's `host` (docs/API.md 6.1; its `target` is the Bluetooth LE remote, not a host). For
 * the default host, `host.connected` says whether a report without `TARGET` goes out (it can
 * disagree with the entry of `hosts` of the same address); that entry gives only the pages and
 * the profile.
 */
export function btTargetHost(
  status: BtStatus | null,
  addr: string | undefined,
): BtHost | undefined {
  if (!status) return undefined;
  const wanted = (addr ?? status.host?.addr)?.toUpperCase();
  const listed = wanted
    ? status.hosts.find((host) => host.addr.toUpperCase() === wanted)
    : undefined;
  if (addr) return listed;
  return status.host
    ? { ...status.host, pages: listed?.pages, profile: listed?.profile }
    : undefined;
}

export function btHostState(status: BtStatus | null, addr: string | undefined): BtHostState {
  if (!status) return 'unknown';
  if (!status.running) return 'stopped';
  return btTargetHost(status, addr)?.connected ? 'connected' : 'disconnected';
}

function btHostHasPage(status: BtStatus | null, addr: string | undefined, page: BtPage): boolean {
  const pages = btTargetHost(status, addr)?.pages;
  return !pages || pages.includes(page);
}

/** Whether the host takes mouse reports; a host without the mouse page drops them all. */
export function btHostTakesMouse(status: BtStatus | null, addr: string | undefined): boolean {
  return btHostHasPage(status, addr, 'mouse');
}

/**
 * Which keys the host takes (`send_host_keyboard_report`, bt_hid.c): `keyboard` all of them;
 * `media` (no keyboard page) a key only as the media key of the same meaning, if there is one;
 * `ps3` a key only as its BD Remote key (digits, arrows, Enter, Back, Menu).
 */
export type BtHostKeys = 'keyboard' | 'media' | 'ps3';

export function btHostKeys(status: BtStatus | null, addr: string | undefined): BtHostKeys {
  if (btTargetHost(status, addr)?.profile === 'ps3') return 'ps3';
  return btHostHasPage(status, addr, 'keyboard') ? 'keyboard' : 'media';
}

/** What a PS3 host types of a text (`text_key_goes_out`): digits and line breaks, as Enter. */
const PS3_TEXT = /^[0-9\r\n]*$/;

/**
 * Why the host would not type a text whole, though the Hub acks it: a host without the keyboard
 * page types none of it; a PS3 host only its digits and line breaks, so it takes a text of those
 * alone (a PIN, a channel number). Null: it types it.
 */
export function btTextRefused(
  status: BtStatus | null,
  addr: string | undefined,
  text: string,
): 'no_keyboard' | 'ps3' | null {
  const keys = btHostKeys(status, addr);
  if (keys === 'media') return 'no_keyboard';
  return keys === 'ps3' && !PS3_TEXT.test(text) ? 'ps3' : null;
}

/** A Bluetooth report the Hub refused: `503` when `hub_btstack` is not running, `400` when bad. */
export class BtRefusedError extends Error {
  constructor(
    readonly code: number | undefined,
    message: string,
  ) {
    super(message);
    this.name = 'BtRefusedError';
  }
}

/**
 * Whether a failed report surely never left the Hub: refused by it, or never sent on the socket.
 * After a timeout or a socket closed under it, the Hub may have sent it to the host already.
 */
export function btReportUnsent(error: unknown): boolean {
  if (error instanceof BtRefusedError) return true;
  return error instanceof HubWsError && error.kind !== 'timeout' && error.kind !== 'closed';
}

async function sendBtAction(
  ws: BtSocket,
  action: string,
  payload: Record<string, unknown>,
  target: string | undefined,
): Promise<void> {
  const ack = await ws.sendAction(action, target ? { ...payload, target } : payload);
  if (!ack.ok) throw new BtRefusedError(ack.code, ack.error ?? `${action} refused (${ack.code})`);
}

/**
 * `tap` presses and lets go; `down` holds the key until its `up`, or until `hub_btstack` lets it
 * go by itself after 10 s (`HOST_KEY_HOLD_MAX_MS`). A second `down` would not stretch that: it
 * first lets the key go, so the host's repeat starts over.
 */
export type BtKeyAction = 'tap' | 'down' | 'up';

/**
 * Sends a key to a host (docs/API.md 10.7): a name `hub_btstack` knows (`enter`, `vol_up`, `f5`),
 * with `ctrl+`, `shift+`, `alt+` or `win+` in front. Without `target`, the Hub's default host.
 */
export function sendBtKey(
  ws: BtSocket,
  key: string,
  keyAction: BtKeyAction = 'tap',
  target?: string,
): Promise<void> {
  return sendBtAction(ws, 'bt_key', { key, keyAction }, target);
}

/** Lets go every key and mouse button held on the host. */
export function releaseAllBtKeys(ws: BtSocket, target?: string): Promise<void> {
  return sendBtKey(ws, 'release_all', 'tap', target);
}

/** The most a text may hold, in bytes (docs/API.md 10.7): `hub_daemon` refuses longer ones. */
export const BT_TEXT_MAX_BYTES = 240;

/**
 * `hub_btstack` types a text one character every 25 ms (`HOST_TEXT_CHAR_MS`, bt_hid.c), after
 * the Hub acked it: a key sent sooner reaches the host in the middle of the text.
 */
export const BT_TEXT_CHAR_MS = 25;

/**
 * How long to wait for each character of a text before the next report: the Hub arms its next
 * tick after a character's work (the report, then a rewrite of `/tmp/bthid_status`), so a text
 * takes more than {@link BT_TEXT_CHAR_MS} a character, and the lateness adds up with its length.
 */
export const BT_TEXT_WAIT_MS = 30;

/**
 * The characters `hub_btstack` can type (`text_char_key` in bt_hid.c), as on a US keyboard; it
 * skips every other one without a word, so a host should be set to the US English layout.
 */
const BT_TEXT_PATTERN = /[a-zA-Z0-9 \n\r\t\-_=+./:;,<>?!@#$%]/;

/** The characters of a text that `hub_btstack` would skip, each once, in their order. */
export function untypeableChars(text: string): string[] {
  return [...new Set([...text].filter((char) => !BT_TEXT_PATTERN.test(char)))];
}

/** When the Hub ends typing the texts sent on each socket (`Date.now()`), from any screen. */
const typedAt = new WeakMap<BtSocket, number>();

/**
 * When the Hub ends typing the texts sent on `ws` so far: a key sent sooner reaches the host in
 * the middle of them. 0, or a time past, once they are typed.
 */
export function btTypedAt(ws: BtSocket): number {
  return typedAt.get(ws) ?? 0;
}

/**
 * Types a text on the host; line breaks become spaces (docs/API.md 10.7a). As it goes,
 * {@link btTypedAt} moves on by {@link BT_TEXT_WAIT_MS} a character, the Hub queueing the texts:
 * a key sent before the Hub's answer waits for it too. A text that surely never left gives its
 * time back, unless another went after it.
 */
export async function sendBtText(ws: BtSocket, text: string, target?: string): Promise<void> {
  const before = btTypedAt(ws);
  const after = Math.max(before, Date.now()) + [...text].length * BT_TEXT_WAIT_MS;
  typedAt.set(ws, after);
  try {
    await sendBtAction(ws, 'bt_text', { text }, target);
  } catch (error) {
    if (btReportUnsent(error) && btTypedAt(ws) === after) typedAt.set(ws, before);
    throw error;
  }
}

export type BtMouseButton = 'left' | 'middle' | 'right';

/** A move by `dx`, `dy` (each -127 to 127) and wheel steps, or a click of one button. */
export type BtMouseReport =
  | { readonly dx: number; readonly dy: number; readonly wheel: number }
  | { readonly click: BtMouseButton };

/** Sends one mouse report (docs/API.md 10.7a). */
export function sendBtMouse(ws: BtSocket, report: BtMouseReport, target?: string): Promise<void> {
  const payload =
    'click' in report
      ? { mouseAction: 'click', button: report.click }
      : { dx: report.dx, dy: report.dy, buttons: 0, wheel: report.wheel };
  return sendBtAction(ws, 'bt_mouse', payload, target);
}

/**
 * The longest script the Hub saves (BT_SCRIPT_MAX_LEN, payload/source/bt_script.h): it refuses a
 * longer one with `400`.
 */
export const BT_SCRIPT_MAX_BYTES = 1013;

/**
 * Saves a macro script as a command of a device (docs/API.md 3.5, `POST /bt/command`): the Hub
 * stores it as `BT:SCRIPT:<script>` with `isMacro`. `200 {"ok": false}`: no such device.
 */
export async function saveBtMacro(
  http: BluetoothHttp,
  deviceId: string,
  name: string,
  script: string,
): Promise<void> {
  const reply = await http.post<{ ok?: boolean } | null>('/bt/command', { deviceId, name, script });
  if (reply?.ok === false) {
    throw new HubError('http', 'The Hub did not store the macro', { status: 200, data: reply });
  }
}
