<script lang="ts">
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Activity, Device } from '../../../lib/services/types';
  import type { MappingScope } from './button-map';
  import KeyLayerPicker from './KeyLayerPicker.svelte';

  /**
   * Which bindings the button map page shows: an activity's (Off included), a device's, or a key
   * layer's ({@link KeyLayerPicker}).
   */
  interface Props {
    scope: MappingScope;
    activityId: string;
    deviceId: string;
    layer: string;
    activities: Activity[];
    devices: Device[];
    layerNames: string[];
    /** A remote without a screen has no device pages. */
    screenless: boolean;
    /** False when the name is refused: the field keeps it. */
    oncreatelayer: (name: string) => boolean;
    /** Names the shown layer `name`, a free and valid one. */
    onrenamelayer: (name: string) => void;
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
    oncreatelayer,
    onrenamelayer,
    ondeletelayer,
  }: Props = $props();

  const segments = $derived<SegmentItem[]>([
    { id: 'activity', label: t('remotes.scope_activity') },
    { id: 'device', label: t('remotes.scope_device'), disabled: screenless },
    { id: 'layer', label: t('remotes.scope_layer') },
  ]);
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
    <SelectField
      label={t('remotes.context_activity')}
      bind:value={activityId}
      options={[
        { value: '-1', label: t('remotes.off_idle') },
        ...activities.map((activity) => ({ value: String(activity.id), label: activity.name })),
      ]}
    />
  {:else if scope === 'device'}
    <SelectField
      label={t('remotes.context_device')}
      bind:value={deviceId}
      options={devices.map((device) => ({ value: String(device.id), label: device.name }))}
    />
  {:else}
    <KeyLayerPicker
      bind:layer
      {layerNames}
      oncreate={oncreatelayer}
      onrename={onrenamelayer}
      ondelete={ondeletelayer}
    />
  {/if}
</section>

<style>
  .context {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }
</style>
