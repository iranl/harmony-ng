<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { showFailure, type SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { deleteDevice, deviceUsersOf } from '../../../lib/services/devices';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { Device } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { usageLines, type UsageLine } from './device-users';

  /**
   * Deletes the device with its commands (docs/UI_INVENTORY.md 7.2.15, 18.06). The Hub refuses
   * while an activity, another device's Bluetooth trigger or a remote key still names it: the
   * page then lists each use with a link to where it can be removed.
   */
  interface Props {
    device: Device;
    http: Pick<HubHttpClient, 'post'>;
    snackbar: Pick<SnackbarService, 'show'>;
    /** The Hub deleted the device. */
    ondeleted: () => void;
  }

  let { device, http, snackbar, ondeleted }: Props = $props();

  let confirming = $state(false);
  let deleting = $state(false);
  let uses = $state<UsageLine[] | null>(null);

  async function remove(): Promise<void> {
    confirming = false;
    deleting = true;
    try {
      await deleteDevice(http, device.id);
      snackbar.show(t('device_settings.deleted', { name: device.name }));
      ondeleted();
    } catch (error) {
      const users = deviceUsersOf(error);
      if (users) uses = usageLines(users);
      else
        showFailure(snackbar, t('device_settings.delete_failed', { error: errorMessage(error) }));
    } finally {
      deleting = false;
    }
  }
</script>

<section aria-labelledby="ds-delete">
  <SectionLabel label={t('device_settings.delete_section')} id="ds-delete" />
  <p class="help">{t('device_settings.delete_help')}</p>
  <div>
    <Button variant="outlined" loading={deleting} onclick={() => (confirming = true)}>
      {t('device_settings.delete')}
    </Button>
  </div>
</section>

<Dialog
  open={confirming}
  destructive
  title={t('device_settings.delete_title', { name: device.name })}
  message={t('device_settings.delete_message', { count: device.commands.length })}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void remove()}
  oncancel={() => (confirming = false)}
/>

<Dialog
  open={uses !== null}
  variant="alert"
  title={t('device_settings.in_use_title', { name: device.name })}
  message={t('device_settings.in_use_message')}
  confirmLabel={t('actions.close')}
  onconfirm={() => (uses = null)}
  oncancel={() => (uses = null)}
>
  <ul class="uses">
    {#each uses ?? [] as use, index (index)}
      <li><a href={use.href} onclick={() => (uses = null)}>{use.text}</a></li>
    {/each}
  </ul>
</Dialog>

<style>
  section {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
    line-height: 1.5;
  }

  .uses {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    margin: 0;
    padding-inline-start: var(--space-5);
  }

  .uses a {
    color: var(--primary);
  }
</style>
