import { SvelteSet } from 'svelte/reactivity';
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
 * time, or the socket closed under it) falls back to nothing, so a toggle is not sent twice.
 */
export class BtSender {
  /** The status line: the last key that went out. */
  status = $state('');

  /** The keys down on a host, `host\ncode`: only their release failing is worth saying. */
  private readonly held = new SvelteSet<string>();
  /** Counts the presses: only the latest one's answer writes the status line. */
  private presses = 0;

  constructor(
    private readonly ws: BtHub,
    private readonly fallback: Pick<CommandSender, 'send' | 'status'>,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
  ) {}

  async send(device: Device, command: DeviceCommand, options: SendOptions = {}): Promise<void> {
    const { action = 'tap', label = command.name } = options;
    if (action === 'hold') return;
    const host = deviceHost(device);
    const code = command.name;
    if (action === 'release') return this.release(device, code, label);
    const press = ++this.presses;
    const state = btHostState(this.ws.btStatus, host);
    const saved = fallbackCommand(device, code);
    if (state === 'disconnected' && saved) return this.fallBack(device, saved, label, press);
    try {
      await sendBtKey(this.ws, code, action === 'press' ? 'down' : 'tap', host);
      if (action === 'press') this.held.add(heldId(host, code));
      if (press === this.presses) {
        const sent = state === 'disconnected' ? 'bt_input.key_kept' : 'bt_input.key_sent';
        this.status = t(sent, { key: label, device: device.name });
      }
    } catch (error) {
      if (press === this.presses) this.status = '';
      if (!btReportUnsent(error)) {
        this.snackbar.show(t('bt_input.key_unsure', { key: label, device: device.name }));
      } else if (saved) {
        await this.fallBack(device, saved, label, press);
      } else {
        this.snackbar.show(t('bt_input.key_failed', { key: label, error: errorMessage(error) }));
      }
    }
  }

  private async fallBack(
    device: Device,
    saved: DeviceCommand,
    label: string,
    press: number,
  ): Promise<void> {
    await this.fallback.send(device, saved, { label });
    if (press === this.presses) this.status = this.fallback.status;
  }

  /** Lets go every key and mouse button held on the device's host (9.01). */
  async releaseAll(device: Device): Promise<void> {
    const host = deviceHost(device);
    for (const id of this.held) if (id.startsWith(heldId(host, ''))) this.held.delete(id);
    try {
      await releaseAllBtKeys(this.ws, host);
      this.status = t('bt_input.released', { device: device.name });
    } catch (error) {
      this.snackbar.show(t('bt_input.release_all_failed', { error: errorMessage(error) }));
    }
  }

  /**
   * A key that went down is let go; one whose press failed (or fell back) is let go too, quietly,
   * in case the press reached the host after all.
   */
  private async release(device: Device, code: string, label: string): Promise<void> {
    const host = deviceHost(device);
    const wasHeld = this.held.delete(heldId(host, code));
    try {
      await sendBtKey(this.ws, code, 'up', host);
    } catch (error) {
      if (!wasHeld) return;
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
