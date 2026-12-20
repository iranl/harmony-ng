<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import SelectField, { type SelectOption } from '../../../lib/components/SelectField.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { isValidLayerName } from './button-map';

  /**
   * The key layer a remote's map page shows, with the layers created, renamed and deleted here: an
   * RF slot's (docs/API.md 7.6) or the Bluetooth remote's (6.7).
   */
  interface Props {
    layer: string;
    /** The layers the map has. */
    layerNames: string[];
    /** The layers offered: those of the map by name, unless the page offers others. */
    options?: SelectOption[];
    /** False when the name is refused: the field keeps it. */
    oncreate: (name: string) => boolean;
    /** Names the shown layer `name`, a free and valid one. */
    onrename: (name: string) => void;
    ondelete: () => void;
  }

  let {
    layer = $bindable(),
    layerNames,
    options = layerNames.map((name) => ({ value: name, label: name })),
    oncreate,
    onrename,
    ondelete,
  }: Props = $props();

  let newLayer = $state('');
  let renaming = $state(false);
  let newName = $state('');
  let renameError = $state('');

  function create(): void {
    const name = newLayer.trim();
    if (name && oncreate(name)) newLayer = '';
  }

  /** Names the layer, or says why the name cannot be used; the same name changes nothing. */
  function rename(): void {
    const name = newName.trim();
    if (name !== layer && !isValidLayerName(name)) renameError = t('remotes.layer_name_invalid');
    else if (name !== layer && layerNames.includes(name)) renameError = t('remotes.layer_exists');
    else {
      if (name !== layer) onrename(name);
      renaming = false;
    }
  }
</script>

<div class="row">
  <div class="grow">
    <SelectField
      label={t('remotes.context_layer')}
      bind:value={layer}
      options={options.length === 0 ? [{ value: '', label: t('remotes.no_layers') }] : options}
    />
  </div>
  {#if layerNames.includes(layer)}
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
    <Button size="small" variant="outlined" onclick={ondelete}>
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
