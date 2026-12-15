import type { HubStore } from './hub.svelte';
import { HubError, type HubHttpClient } from './http';
import type { BtPage, BtPairingRequest, BtStatus } from './types';

/**
 * The Hub as a Bluetooth keyboard (docs/API.md 6.1 to 6.5a): `hub_btstack`'s status, pairing mode
 * with its PIN, and the hosts it paired with. The status is also pushed as `bt_status` (10.11).
 */
export type BluetoothHttp = Pick<HubHttpClient, 'get' | 'post'>;

export function getBtStatus(http: BluetoothHttp): Promise<BtStatus> {
  return http.get<BtStatus>('/api/bt-status');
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

async function sendBtAction(
  ws: BtSocket,
  action: string,
  payload: Record<string, unknown>,
  target: string | undefined,
): Promise<void> {
  const ack = await ws.sendAction(action, target ? { ...payload, target } : payload);
  if (!ack.ok) throw new BtRefusedError(ack.code, ack.error ?? `${action} refused (${ack.code})`);
}

/** `tap` presses and lets go; `down` holds the key until its `up` (or 10 s on the Hub). */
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

/** Types a text on the host; line breaks become spaces (docs/API.md 10.7a). */
export function sendBtText(ws: BtSocket, text: string, target?: string): Promise<void> {
  return sendBtAction(ws, 'bt_text', { text }, target);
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
 * The longest script the Hub stores whole: it keeps `BT:SCRIPT:<script>` in 1024 bytes
 * (payload/source/http_api_commands.c), so a longer one would be cut.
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
