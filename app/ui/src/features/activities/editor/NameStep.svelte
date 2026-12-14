<script lang="ts">
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import ActivityIconGrid from '../ActivityIconGrid.svelte';
  import { MAX_ORDER, type ActivityDraft } from '../draft';

  /** Name, icon and Display Order (docs/UI_INVENTORY.md 6.08). */
  interface Props {
    draft: ActivityDraft;
    /** Shows the missing name as an error, once the user tried to go on. */
    showErrors: boolean;
  }

  let { draft = $bindable(), showErrors }: Props = $props();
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
    activity={{ name: draft.name, type: draft.rest.type as string | undefined }}
    onchange={(key) => (draft.icon = key)}
  />
</div>

<style>
  .name-step {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
</style>
