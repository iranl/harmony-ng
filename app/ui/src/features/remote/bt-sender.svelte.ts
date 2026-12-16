import { SvelteMap } from 'svelte/reactivity';
import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import {
  btHostState,
  btReportUnsent,
  releaseAllBtKeys,
  sendBtKey,
  type BtHub,
} from '../../lib/services/bluetooth';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { errorMessage } from '../../lib/util/errors';
import type { CommandSender, SendOptions } from '../devices/command-sender.svelte';
import { StatusSender } from '../devices/status-sender.svelte';
import { deviceHost, fallbackCommand } from './bt-keys';

/**
 * Sends the Bluetooth keyboard's keys (UI_INVENTORY 3.17 to 3.19) as the remote's keys send
 * commands, so they share {@link RemoteKey} and its hold machinery: `command.name` is the key's
 * Bluetooth name, sent to the host the device is linked to.
 *
 * A tap is one `tap`. A held key goes `down`, stays down while the host repeats it (the beats
 * send nothing) and goes `up` when let go, or after 10 s, when `hub_btstack` lets it go itself.
 *
 * A key that cannot reach the host falls back to the device's saved command of that function, if
 * it has one (3.19): when the host is not connected (the Hub would only keep the first key until
 * it connects again), or when the Hub refused the key. A key that may have gone out (no answer in
 * time, or the socket closed under it) falls back to nothing, so a toggle is not sent twice. A
 * held key that falls back is held on the saved command, whose beats the Hub repeats, and sends
 * no Bluetooth key at all: a `TARGET` line alone makes `hub_btstack` connect that host again.
 */
export class BtSender extends StatusSender {
  /**
   * The held keys, `host\ncode`: down on the host (only their release failing is worth saying),
   * maybe down (in flight, or no answer: let go quietly), or held on their saved command.
   */
  private readonly pressed = new SvelteMap<string, 'down' | 'unsure' | DeviceCommand>();
  /** Counts the presses: only the latest one's answer writes the status line. */
  private presses = 0;

  constructor(
    private readonly ws: BtHub,
    private readonly fallback: Pick<CommandSender, 'send' | 'status'>,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
  ) {
    super();
  }

  async send(device: Device, command: DeviceCommand, options: SendOptions = {}): Promise<void> {
    const { action = 'tap', label = command.name } = options;
    const host = deviceHost(device);
    const code = command.name;
    const id = heldId(host, code);
    if (action === 'hold') {
      const held = this.pressed.get(id);
      if (typeof held === 'object') await this.fallback.send(device, held, { action, label });
      return;
    }
    if (action === 'release') return this.release(device, code, label);
    const press = ++this.presses;
    const state = btHostState(this.ws.btStatus, host);
    const saved = fallbackCommand(device, code);
    if (state === 'disconnected' && saved) {
      return this.fallBack(device, saved, { action, label }, press, id);
    }
    if (action === 'press') this.pressed.set(id, 'unsure');
    try {
      await sendBtKey(this.ws, code, action === 'press' ? 'down' : 'tap', host);
      // A key let go while its press was on the way stays let go.
      if (this.pressed.get(id) === 'unsure') this.pressed.set(id, 'down');
      if (press === this.presses) {
        const sent = state === 'disconnected' ? 'bt_input.key_kept' : 'bt_input.key_sent';
        this.status = t(sent, { key: label, device: device.name });
      }
    } catch (error) {
      if (press === this.presses) this.status = '';
      if (!btReportUnsent(error)) {
        this.snackbar.show(t('bt_input.key_unsure', { key: label, device: device.name }));
        return;
      }
      // The key never left: a press still held is held on the saved command, if any.
      const held = action === 'press' && this.pressed.delete(id);
      if (saved) {
        await this.fallBack(device, saved, { action: held ? 'press' : 'tap', label }, press, id);
      } else {
        this.snackbar.show(t('bt_input.key_failed', { key: label, error: errorMessage(error) }));
      }
    }
  }

  private async fallBack(
    device: Device,
    saved: DeviceCommand,
    options: SendOptions,
    press: number,
    id: string,
  ): Promise<void> {
    if (options.action === 'press') this.pressed.set(id, saved);
    await this.fallback.send(device, saved, options);
    if (press === this.presses) this.status = this.fallback.status;
  }

  /** Lets go every key and mouse button held on the device's host (9.01). */
  async releaseAll(device: Device): Promise<void> {
    const host = deviceHost(device);
    for (const [id, held] of this.pressed) {
      // A key held on its saved command is not a Bluetooth key: its own release lets it go.
      if (id.startsWith(heldId(host, '')) && typeof held === 'string') this.pressed.delete(id);
    }
    try {
      await releaseAllBtKeys(this.ws, host);
      this.status = t('bt_input.released', { device: device.name });
    } catch (error) {
      this.snackbar.show(t('bt_input.release_all_failed', { error: errorMessage(error) }));
    }
  }

  /**
   * A key that went down is let go; one that may have gone down is let go too, quietly. A key held
   * on its saved command is let go there; one whose press never left sends nothing.
   */
  private async release(device: Device, code: string, label: string): Promise<void> {
    const host = deviceHost(device);
    const id = heldId(host, code);
    const held = this.pressed.get(id);
    this.pressed.delete(id);
    if (held === undefined) return;
    if (typeof held === 'object') {
      return this.fallback.send(device, held, { action: 'release', label });
    }
    try {
      await sendBtKey(this.ws, code, 'up', host);
    } catch (error) {
      if (held === 'unsure') return;
      this.snackbar.show(
        t('bt_input.release_failed', {
          key: label,
          device: device.name,
          error: errorMessage(error),
        }),
      );
    }
  }
}

const heldId = (host: string | undefined, code: string) => `${host ?? ''}\n${code}`;
