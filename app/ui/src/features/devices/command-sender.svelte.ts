import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
import { t } from '../../lib/i18n/index.svelte';
import { appHubHttp } from '../../lib/services/app-hub';
import { sendDeviceCommand } from '../../lib/services/devices';
import { HubError, type HubHttpClient } from '../../lib/services/http';
import type { Device, DeviceCommand } from '../../lib/services/types';
import { errorMessage } from '../../lib/util/errors';

/**
 * Sends a device's commands from the Devices tab, straight to the device and outside any activity
 * (docs/UI_DESIGN.md 7.5). What went out is said in a status line; a failure in a snackbar with
 * Retry (section 10.3), so a refused command never looks sent.
 */
export class CommandSender {
  /** The status line: the last command that went out. */
  status = $state('');

  constructor(
    private readonly http: Pick<HubHttpClient, 'post'> = appHubHttp,
    private readonly snackbar: Pick<SnackbarService, 'show'> = appSnackbar(),
  ) {}

  async send(device: Device, command: DeviceCommand): Promise<void> {
    const name = command.name;
    try {
      await sendDeviceCommand(this.http, device.id, command);
      this.status = t('devices.sent', { command: name, device: device.name });
    } catch (error) {
      this.status = '';
      // A session that ended brings the sign-in card: no message of its own.
      if (error instanceof HubError && error.kind === 'unauthorized') return;
      const unreachable =
        error instanceof HubError && (error.kind === 'network' || error.kind === 'timeout');
      const message = unreachable
        ? t('devices.send_unreachable', { command: name })
        : t('devices.send_failed', { command: name, error: errorMessage(error) });
      // Retry where it can help: a request that never left, or a Hub that failed to send
      // (docs/API.md 5.1: 500, 503). A timed-out press may have gone out (a toggle would toggle
      // twice), and a refusal (400, 409) refuses again.
      const retry =
        error instanceof HubError &&
        (error.kind === 'network' || (error.status !== null && error.status >= 500));
      this.snackbar.show(
        message,
        retry
          ? {
              action: { label: t('actions.retry'), onclick: () => void this.send(device, command) },
            }
          : {},
      );
    }
  }
}
