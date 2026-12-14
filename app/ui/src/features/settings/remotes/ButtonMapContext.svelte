<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Activity, Device } from '../../../lib/services/types';
  import type { MappingScope } from './button-map';

  /**
   * Which bindings the button map page shows: an activity's (Off included), a device's, or a key
   * layer's, with the layers created and deleted here.
   */
  interface Props {
    scope: MappingScope;
    activityId: string;
    deviceId: string;
    layer: string;
    activities: Activity[];
    devices: Device[];
    layerNames: string[];
    /** A remote without a screen has no device pages; the B25 map has no layers. */
    screenless: boolean;
    bluetooth: boolean;
    /** False when the name is refused: the field keeps it. */
    oncreatelayer: (name: string) => boolean;
    ondeletelayer: () => void;
  }

  let {
    scope = $bindable(),
    activityId = $bindable(),
    deviceId = $bindable(),
    layer = $bindable(),
    activities,
    devices,
    layerNames,
    screenless,
    bluetooth,
    oncreatelayer,
    ondeletelayer,
  }: Props = $props();

  let newLayer = $state('');

  const segments = $derived<SegmentItem[]>([
    { id: 'activity', label: t('remotes.scope_activity') },
    { id: 'device', label: t('remotes.scope_device'), disabled: screenless },
    { id: 'layer', label: t('remotes.scope_layer'), disabled: bluetooth },
  ]);

  function create(): void {
    const name = newLayer.trim();
    if (name && oncreatelayer(name)) newLayer = '';
  }
</script>

<section class="context">
  <SectionLabel label={t('remotes.scope_label')} />
  <SegmentedTabs
    label={t('remotes.scope_label')}
    {segments}
    selected={scope}
    onselect={(id) => (scope = id as MappingScope)}
  />

  {#if scope === 'activity'}
    <label class="field">
      <span>{t('remotes.context_activity')}</span>
      <select bind:value={activityId}>
        <option value="-1">{t('remotes.off_idle')}</option>
        {#each activities as activity (activity.id)}
          <option value={String(activity.id)}>{activity.name}</option>
        {/each}
      </select>
    </label>
  {:else if scope === 'device'}
    <label class="field">
      <span>{t('remotes.context_device')}</span>
      <select bind:value={deviceId}>
        {#each devices as device (device.id)}
          <option value={String(device.id)}>{device.name}</option>
        {/each}
      </select>
    </label>
  {:else}
    <div class="row">
      <label class="field grow">
        <span>{t('remotes.context_layer')}</span>
        <select bind:value={layer}>
          {#if layerNames.length === 0}
            <option value="">{t('remotes.no_layers')}</option>
          {:else}
            {#each layerNames as name (name)}
              <option value={name}>{name}</option>
            {/each}
          {/if}
        </select>
      </label>
      {#if layer}
        <Button size="small" variant="outlined" onclick={ondeletelayer}>
          {t('remotes.delete_layer')}
        </Button>
      {/if}
    </div>
    <div class="row">
      <TextField
        label={t('remotes.new_layer')}
        placeholder={t('remotes.layer_name_prompt')}
        bind:value={newLayer}
      />
      <Button size="small" variant="tonal" onclick={create}>{t('remotes.create_layer')}</Button>
    </div>
  {/if}
</section>

<style>
  .context {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .row {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: var(--space-2);
  }

  .grow {
    flex: 1;
  }

  .field {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    color: var(--text-variant);
    font-size: var(--size-label);
  }

  select {
    min-height: 40px;
    padding: 0 var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-sm);
    background: var(--surface);
    color: var(--text);
    font: inherit;
  }
</style>
