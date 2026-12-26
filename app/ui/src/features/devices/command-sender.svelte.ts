import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import { appHubHttp } from '../../lib/services/app-hub';
import { sendDeviceCommand, type KeyAction } from '../../lib/services/devices';
import { HubError, hubUnreachable, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { errorMessage } from '../../lib/util/errors';
import { StatusSender } from './status-sender.svelte';

export interface SendOptions {
  /** The part of a key press; a tap when left out. */
  action?: KeyAction;
  /** The remote key that sent it, for the status line: "OK → Shield · Select". */
  label?: string;
  /** A saved button's fixed value for its command (docs/API.md 12.4). */
  value?: number | string;
  /** Instead of `value`: how much a saved button changes its slider by (12.4). */
  by?: number;
  /** What the command is shown as (a Home Assistant command's label): the line and log say it. */
  title?: string;
}

/** One command that went out, or that the Hub refused, for the send log. */
export interface SentCommand {
  readonly id: number;
  /** When it was pressed, in milliseconds since the epoch. */
  readonly at: number;
  readonly label?: string;
  readonly device: string;
  readonly command: string;
  /** Why it was not sent; undefined once the Hub took it, and while it is on its way. */
  error?: string;
  pending: boolean;
}

/** The send log keeps this many, newest first. */
const LOG_SIZE = 50;

/**
 * Sends a device's commands, straight to the device and outside any activity (docs/UI_DESIGN.md
 * 7.3, 7.5). What went out is said in a status line and kept in a log; a failure is shown in a
 * snackbar, with Retry where it helps (section 10.3), so a refused command never looks sent.
 */
export class CommandSender extends StatusSender {
  /** The presses of this screen, newest first. */
  log = $state<SentCommand[]>([]);

  constructor(
    private readonly http: Pick<HubHttpClient, 'post'> = appHubHttp,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
  ) {
    super();
  }

  /** Counts the presses: only the latest one's answer writes the status line. */
  private presses = 0;

  /**
   * Clears the status line for another device: the answer of a press still on its way is
   * dropped, so the previous device's line never shows on the next one's page.
   */
  clearStatus(): void {
    this.presses += 1;
    this.status = '';
  }

  async send(device: Device, command: DeviceCommand, options: SendOptions = {}): Promise<void> {
    const { action = 'tap', label, value, by } = options;
    // The holds of a held key belong to its press, which the line and the log show. A lost hold
    // costs a beat: an infrared code stops after 600 ms without one (docs/API.md 5.1).
    if (action === 'hold') {
      await sendDeviceCommand(this.http, device.id, command, { action, value, by }).catch(
        () => undefined,
      );
      return;
    }
    if (action === 'release') return this.release(device, command, label, by);
    const name = options.title || command.name;
    const press = ++this.presses;
    const entry = this.record({ label, device: device.name, command: name });
    try {
      await sendDeviceCommand(this.http, device.id, command, { action, value, by });
      entry.pending = false;
      if (press === this.presses) {
        this.status = label
          ? t('remote.key_target', { key: label, device: device.name, command: name })
          : t('devices.sent', { command: name, device: device.name });
      }
    } catch (error) {
      entry.pending = false;
      entry.error = errorMessage(error);
      if (press === this.presses) this.status = '';
      // A session that ended brings the sign-in card: no message of its own.
      if (error instanceof HubError && error.kind === 'unauthorized') return;
      const message = hubUnreachable(error)
        ? t('devices.send_unreachable', { command: name })
        : t('devices.send_failed', { command: name, error: errorMessage(error) });
      // Retry where it can help: a request that never left, or a full send queue (docs/API.md
      // 5.1: 503). A timed-out press may have gone out (a toggle would toggle twice), a refusal
      // (400, 409) refuses again, and a 500 also answers an unknown device or command. The key
      // of a held press is let go by now: it is pressed again, not retried.
      const retry =
        action === 'tap' &&
        error instanceof HubError &&
        (error.kind === 'network' || error.status === 503);
      this.snackbar.show(
        message,
        retry
          ? {
              action: {
                label: t('actions.retry'),
                onclick: () => void this.send(device, command, options),
              },
            }
          : {},
      );
    }
  }

  /**
   * Lets a held key go. A Bluetooth key stays down until its release, the Hub letting it go only
   * after 10 s (hub_btstack `HOST_KEY_HOLD_MAX_MS`): a release that never left goes again once,
   * and one that still fails is logged and said, as the key may still be down. A key that changes
   * a slider names its step: two of them on one slider are two keys (docs/API.md 12.4).
   */
  private async release(
    device: Device,
    command: DeviceCommand,
    label?: string,
    by?: number,
  ): Promise<void> {
    const send = () => sendDeviceCommand(this.http, device.id, command, { action: 'release', by });
    try {
      await send().catch((error: unknown) => {
        if (error instanceof HubError && error.kind === 'network') return send();
        throw error;
      });
    } catch (error) {
      const entry = this.record({ label, device: device.name, command: command.name });
      entry.pending = false;
      entry.error = errorMessage(error);
      if (error instanceof HubError && error.kind === 'unauthorized') return;
      this.snackbar.show(
        t('remote.release_failed', {
          command: command.name,
          device: device.name,
          error: errorMessage(error),
        }),
      );
    }
  }

  /** Adds a press to the log and returns its entry, live, to fill in with the Hub's answer. */
  private record(sent: Pick<SentCommand, 'label' | 'device' | 'command'>): SentCommand {
    const id = (this.log[0]?.id ?? 0) + 1;
    this.log = [{ ...sent, id, at: Date.now(), pending: true }, ...this.log].slice(0, LOG_SIZE);
    return this.log[0];
  }
}
