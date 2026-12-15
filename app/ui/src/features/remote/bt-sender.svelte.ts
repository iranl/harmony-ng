import { SvelteSet } from 'svelte/reactivity';
import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import { releaseAllBtKeys, sendBtKey, type BtSocket } from '../../lib/services/bluetooth';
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
 * send nothing) and goes `up` when let go. A key the Hub cannot send falls back to the device's
 * saved command of that function, if it has one; else a snackbar says why.
 */
export class BtSender {
  /** The status line: the last key that went out. */
  status = $state('');

  /** The keys down on a host, `host\ncode`: only their release failing is worth saying. */
  private readonly held = new SvelteSet<string>();
  /** Counts the presses: only the latest one's answer writes the status line. */
  private presses = 0;

  constructor(
    private readonly ws: BtSocket,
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
    try {
      await sendBtKey(this.ws, code, action === 'press' ? 'down' : 'tap', host);
      if (action === 'press') this.held.add(heldId(host, code));
      if (press === this.presses) {
        this.status = t('bt_input.key_sent', { key: label, device: device.name });
      }
    } catch (error) {
      if (press === this.presses) this.status = '';
      const saved = fallbackCommand(device, code);
      if (!saved) {
        this.snackbar.show(t('bt_input.key_failed', { key: label, error: errorMessage(error) }));
        return;
      }
      await this.fallback.send(device, saved, { label });
      if (press === this.presses) this.status = this.fallback.status;
    }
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
