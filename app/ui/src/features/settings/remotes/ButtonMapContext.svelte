<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SegmentedTabs, { type SegmentItem } from '../../../lib/components/SegmentedTabs.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { Activity, Device } from '../../../lib/services/types';
  import { isValidLayerName, type MappingScope } from './button-map';

  /**
   * Which bindings the button map page shows: an activity's (Off included), a device's, or a key
   * layer's, with the layers created, renamed and deleted here.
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

  let newLayer = $state('');
  let renaming = $state(false);
  let newName = $state('');
  let renameError = $state('');

  const segments = $derived<SegmentItem[]>([
    { id: 'activity', label: t('remotes.scope_activity') },
    { id: 'device', label: t('remotes.scope_device'), disabled: screenless },
    { id: 'layer', label: t('remotes.scope_layer') },
  ]);

  function create(): void {
    const name = newLayer.trim();
    if (name && oncreatelayer(name)) newLayer = '';
  }

  /** Names the layer, or says why the name cannot be used; the same name changes nothing. */
  function rename(): void {
    const name = newName.trim();
    if (name !== layer && !isValidLayerName(name)) renameError = t('remotes.layer_name_invalid');
    else if (name !== layer && layerNames.includes(name)) renameError = t('remotes.layer_exists');
    else {
      if (name !== layer) onrenamelayer(name);
      renaming = false;
    }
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
        <!-- An activity's own layer is named after it (docs/API.md 7.6): it keeps that name. -->
        {#if isValidLayerName(layer)}
          <Button
            size="small"
            variant="outlined"
            onclick={() => {
              newName = layer;
              renameError = '';
              renaming = true;
            }}
          >
            {t('remotes.rename_layer')}
          </Button>
        {/if}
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

<FormSheet
  open={renaming}
  title={t('remotes.rename_layer_title', { name: layer })}
  closeLabel={t('actions.close')}
  submitLabel={t('remotes.rename_layer')}
  error={renameError || null}
  onsubmit={rename}
  onclose={() => (renaming = false)}
>
  <TextField
    label={t('remotes.layer_name')}
    hint={t('remotes.layer_rename_hint')}
    autocomplete="off"
    bind:value={newName}
  />
</FormSheet>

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
