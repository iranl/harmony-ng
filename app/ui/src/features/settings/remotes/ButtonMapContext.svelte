<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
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
    /** A remote without a screen has no device pages. */
    screenless: boolean;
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
    oncreatelayer,
    ondeletelayer,
  }: Props = $props();

  let newLayer = $state('');

  const segments = $derived<SegmentItem[]>([
    { id: 'activity', label: t('remotes.scope_activity') },
    { id: 'device', label: t('remotes.scope_device'), disabled: screenless },
    { id: 'layer', label: t('remotes.scope_layer') },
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
    <div class="row">
      <div class="grow">
        <SelectField
          label={t('remotes.context_layer')}
          bind:value={layer}
          options={layerNames.length === 0
            ? [{ value: '', label: t('remotes.no_layers') }]
            : layerNames.map((name) => ({ value: name, label: name }))}
        />
      </div>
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
</style>
