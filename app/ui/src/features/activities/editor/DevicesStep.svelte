<script lang="ts">
  import downIcon from '@phosphor-icons/core/assets/regular/arrow-down.svg?raw';
  import upIcon from '@phosphor-icons/core/assets/regular/arrow-up.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import minusIcon from '@phosphor-icons/core/assets/regular/x.svg?raw';
  import Icon from '../../../lib/components/Icon.svelte';
  import IconButton from '../../../lib/components/IconButton.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../../lib/icons/phosphor';
  import type { Device } from '../../../lib/services/types';
  import { powerRole, withDeviceInput, type ActivityDraft, type PowerRole } from '../draft';
  import { moveItem } from '../../../lib/util/list';

  /**
   * The participating devices and their power-on order (docs/UI_INVENTORY.md 6.09): the Hub
   * powers them on in this order, each in the way its role says, and off when they are no longer
   * needed.
   */
  interface Props {
    draft: ActivityDraft;
    devices: Device[];
  }

  let { draft = $bindable(), devices }: Props = $props();

  const paths = {
    up: phosphorPaths(upIcon),
    down: phosphorPaths(downIcon),
    add: phosphorPaths(plusIcon),
    remove: phosphorPaths(minusIcon),
  };

  const roleKeys: Record<PowerRole, MessageKey> = {
    always_on: 'activity_editor.role_always_on',
    sequence: 'activity_editor.role_sequence',
    discrete: 'activity_editor.role_discrete',
    toggle: 'activity_editor.role_toggle',
    none: 'activity_editor.role_none',
  };

  const others = $derived(devices.filter((device) => !draft.deviceIds.includes(device.id)));
  const byId = (id: string): Device | undefined => devices.find((device) => device.id === id);

  function remove(id: string): void {
    const device = byId(id);
    draft.deviceIds = draft.deviceIds.filter((candidate) => candidate !== id);
    // Its input goes with it: no input is set on a device the activity does not use.
    if (device) draft.startSequence = withDeviceInput(draft.startSequence, device, null);
  }
</script>

<div class="devices-step">
  <SectionLabel id="chosen-label" label={t('activity_editor.power_order')} level={3} />
  {#if draft.deviceIds.length === 0}
    <p class="empty">{t('activity_editor.no_devices')}</p>
  {:else}
    <ListGroup labelledby="chosen-label">
      {#each draft.deviceIds as id, index (id)}
        {@const device = byId(id)}
        <ListRow
          title={t('activity_editor.device_position', {
            position: index + 1,
            name: device?.name ?? t('activity_editor.deleted_device'),
          })}
          subtitle={device ? t(roleKeys[powerRole(device)]) : undefined}
        >
          {#snippet trailing()}
            <IconButton
              variant="ghost"
              aria-label={t('activity_editor.power_earlier', { name: device?.name ?? id })}
              disabled={index === 0}
              onclick={() => (draft.deviceIds = moveItem(draft.deviceIds, index, index - 1))}
            >
              {#snippet icon()}<Icon paths={paths.up} size={20} />{/snippet}
            </IconButton>
            <IconButton
              variant="ghost"
              aria-label={t('activity_editor.power_later', { name: device?.name ?? id })}
              disabled={index === draft.deviceIds.length - 1}
              onclick={() => (draft.deviceIds = moveItem(draft.deviceIds, index, index + 1))}
            >
              {#snippet icon()}<Icon paths={paths.down} size={20} />{/snippet}
            </IconButton>
            <IconButton
              variant="ghost"
              aria-label={t('activity_editor.remove_device', { name: device?.name ?? id })}
              onclick={() => remove(id)}
            >
              {#snippet icon()}<Icon paths={paths.remove} size={20} />{/snippet}
            </IconButton>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}

  {#if others.length > 0}
    <SectionLabel id="others-label" label={t('activity_editor.add_devices')} level={3} />
    <ListGroup labelledby="others-label">
      {#each others as device (device.id)}
        <ListRow title={device.name} subtitle={t(roleKeys[powerRole(device)])}>
          {#snippet trailing()}
            <IconButton
              aria-label={t('activity_editor.add_device', { name: device.name })}
              onclick={() => (draft.deviceIds = [...draft.deviceIds, device.id])}
            >
              {#snippet icon()}<Icon paths={paths.add} size={20} />{/snippet}
            </IconButton>
          {/snippet}
        </ListRow>
      {/each}
    </ListGroup>
  {/if}
</div>

<style>
  .devices-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .empty {
    margin: 0;
    color: var(--text-variant);
  }
</style>
