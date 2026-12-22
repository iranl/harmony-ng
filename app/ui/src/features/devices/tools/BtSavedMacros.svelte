<script lang="ts">
  import trashIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import { t } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import { deleteCommand } from '../../../lib/services/commands';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { Device, DeviceCommand } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { savedMacros } from './bt-macro.svelte';

  /**
   * The Bluetooth macros saved with the devices (UI_INVENTORY 9.09): a tap opens one in the
   * studio; an administrator may delete one, after a confirmation.
   */
  interface Props {
    devices: readonly Device[];
    http: Pick<HubHttpClient, 'post'>;
    canDelete: boolean;
    onopen: (script: string) => void;
    /** A delete went through: the device list is read again. */
    ondeleted: () => void;
  }

  let { devices, http, canDelete, onopen, ondeleted }: Props = $props();

  const uid = $props.id();
  const trashPaths = phosphorPaths(trashIcon);
  const groups = $derived(savedMacros(devices));

  let doomed = $state<{ device: Device; command: DeviceCommand } | null>(null);
  let deleting = $state(false);

  async function remove(): Promise<void> {
    if (!doomed || deleting) return;
    const { device, command } = doomed;
    deleting = true;
    try {
      await deleteCommand(http, device.id, command);
      ondeleted();
    } catch (error) {
      appSnackbar().show(
        t('bt_tool.delete_failed', { name: command.name, error: errorMessage(error) }),
      );
    } finally {
      deleting = false;
      doomed = null;
    }
  }

  /** A script's first step, as the row's subtitle. */
  const firstLine = (script: string) =>
    script
      .split(/\r?\n/)
      .map((line) => line.trim())
      .find((line) => line && !line.startsWith('#')) ?? '';
</script>

<section aria-labelledby={uid}>
  <SectionLabel id={uid} label={t('bt_tool.saved_title')} />
  {#if groups.length === 0}
    <p class="empty">{t('bt_tool.saved_none')}</p>
  {:else}
    {#each groups as { device, macros } (device.id)}
      <SectionLabel level={3} id={`${uid}-${device.id}`} label={device.name} />
      <ListGroup labelledby={`${uid}-${device.id}`}>
        {#each macros as { command, script }, index (command.id ?? `${command.name}#${index}`)}
          <ListRow title={command.name} subtitle={firstLine(script)} onclick={() => onopen(script)}>
            {#snippet trailing()}
              {#if canDelete}
                <IconButton
                  aria-label={t('bt_tool.delete', { name: command.name })}
                  icon={trash}
                  onclick={() => (doomed = { device, command })}
                />
              {/if}
            {/snippet}
          </ListRow>
        {/each}
      </ListGroup>
    {/each}
  {/if}
</section>

<Dialog
  open={doomed !== null}
  title={t('bt_tool.delete_title', { name: doomed?.command.name ?? '' })}
  message={t('bt_tool.delete_message', { device: doomed?.device.name ?? '' })}
  destructive
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  confirmDisabled={deleting}
  onconfirm={() => void remove()}
  oncancel={() => (doomed = null)}
/>

{#snippet trash()}<Icon paths={trashPaths} />{/snippet}

<style>
  .empty {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
