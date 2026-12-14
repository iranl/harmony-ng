<script lang="ts">
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Device, RemoteKeyBinding } from '../../../lib/services/types';
  import { deviceById, summarizeBinding, type Names } from './button-map';
  import { presetChanges, type PresetChange, type PresetKind } from './presets';
  import { keyName } from './remote-drawings';

  /**
   * A preset (docs/UI_INVENTORY.md 11.3.15 and 11.3.16): the keys a device's commands would bind,
   * each with what it replaces, shown before the user applies them.
   */
  interface Props {
    kind: PresetKind;
    names: Names;
    /** The scope's own bindings, which the preset replaces. */
    own: Readonly<Record<string, RemoteKeyBinding | undefined>>;
    /** The device the keys go to; null to let the user pick it. */
    fixedDevice: string | null;
    /** The device picked first. */
    initialDevice: string;
    onapply: (deviceId: string, changes: PresetChange[]) => void;
    onclose: () => void;
  }

  let { kind, names, own, fixedDevice, initialDevice, onapply, onclose }: Props = $props();

  let picked = $state('');
  const deviceId = $derived(fixedDevice ?? (picked || initialDevice));
  const device = $derived<Device | null>(deviceById(names.devices, deviceId));
  const changes = $derived(presetChanges(kind, device, own));
</script>

<FormSheet
  open
  title={t(kind === 'navigation' ? 'remote_map.preset_navigation' : 'remote_map.preset_numbers')}
  closeLabel={t('actions.close')}
  message={t(
    kind === 'navigation'
      ? 'remote_map.preset_navigation_detail'
      : 'remote_map.preset_numbers_detail',
  )}
  submitLabel={t('remote_map.preset_apply', { count: changes.length })}
  error={changes.length === 0 ? t('remote_map.preset_none') : null}
  onsubmit={() => changes.length > 0 && onapply(deviceId, changes)}
  {onclose}
>
  {#if fixedDevice === null}
    <SelectField
      label={t('remote_map.preset_device')}
      value={deviceId}
      options={names.devices.map((d) => ({ value: String(d.id), label: d.name }))}
      onchange={(value) => (picked = value)}
    />
  {/if}
  {#if changes.length > 0}
    <ListGroup label={t('remote_map.preset_preview')}>
      {#each changes as change (change.key)}
        <ListRow
          title={`${keyName(change.key)} → ${change.command}`}
          subtitle={change.replaces
            ? t('remote_map.preset_replaces', {
                binding: summarizeBinding(change.replaces, names),
              })
            : undefined}
        />
      {/each}
    </ListGroup>
  {/if}
</FormSheet>
