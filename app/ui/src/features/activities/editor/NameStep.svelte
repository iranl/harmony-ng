<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import type { IconPickerHttp } from '../../../lib/components/IconPicker.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import ActivityIconGrid from '../ActivityIconGrid.svelte';
  import ActivityIconPicker from '../ActivityIconPicker.svelte';
  import { MAX_ORDER, type ActivityDraft } from '../draft';

  /**
   * Name, icon and Display Order (docs/UI_INVENTORY.md 6.08): the 28 icons of the legacy editor,
   * and every other one in the full picker.
   */
  interface Props {
    draft: ActivityDraft;
    /** Shows the missing name as an error, once the user tried to go on. */
    showErrors: boolean;
    http?: IconPickerHttp;
  }

  let { draft = $bindable(), showErrors, http }: Props = $props();

  let choosingIcon = $state(false);
  const activity = $derived({ name: draft.name, type: draft.rest.type as string | undefined });
</script>

<div class="name-step">
  <TextField
    label={t('activity_editor.name')}
    bind:value={draft.name}
    autocomplete="off"
    error={showErrors && draft.name.trim() === '' ? t('activity_editor.name_required') : undefined}
  />
  <Stepper
    label={t('activity_editor.order')}
    hint={t('activity_editor.order_hint')}
    decrementLabel={t('activity_editor.less')}
    incrementLabel={t('activity_editor.more')}
    bind:value={draft.order}
    min={0}
    max={MAX_ORDER}
  />
  <SectionLabel id="icon-label" label={t('activity_editor.icon')} level={3} />
  <ActivityIconGrid
    label={t('activity_editor.icon')}
    value={draft.icon}
    {activity}
    onchange={(key) => (draft.icon = key)}
  />
  <div class="more">
    <Button variant="text" onclick={() => (choosingIcon = true)}>
      {t('activity_editor.more_icons')}
    </Button>
  </div>
</div>

<Sheet
  open={choosingIcon}
  title={t('activity_editor.icon')}
  closeLabel={t('actions.close')}
  onclose={() => (choosingIcon = false)}
>
  <ActivityIconPicker
    label={t('activity_editor.icon')}
    value={draft.icon}
    {activity}
    {http}
    onchange={(key) => {
      draft.icon = key;
      choosingIcon = false;
    }}
  />
</Sheet>

<style>
  .name-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .more {
    display: flex;
  }
</style>
