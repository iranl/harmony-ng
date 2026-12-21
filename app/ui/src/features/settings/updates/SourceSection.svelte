<script lang="ts">
  import { onMount } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import {
    getHubSettings,
    saveHubSettings,
    type HubSettingsChange,
  } from '../../../lib/services/hubSettings';
  import type { HubSettings } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import { sourceChange, sourceError, sourceForm } from './source-form';

  /**
   * The update source and the Hub's daily check (docs/UI_INVENTORY.md 16.14). The source has its
   * own Save: Check and Install use the stored one, so `pending` tells them a new one waits. The
   * daily check saves when it is switched (docs/UI_DESIGN.md 10.2, switches that act at once).
   */
  interface Props {
    http: Pick<HubHttpClient, 'get' | 'post'>;
    /** A source typed and not saved yet. */
    pending?: boolean;
  }

  let { http, pending = $bindable(false) }: Props = $props();

  let saved = $state.raw<HubSettings | null>(null);
  let source = $state('');
  let daily = $state(true);
  let saving = $state(false);

  const change = $derived(saved ? sourceChange(source, saved) : null);
  const error = $derived(sourceError(source));
  $effect(() => {
    pending = change !== null;
  });

  guardUnsavedChanges(() => change !== null, { saving: () => saving });

  function show(settings: HubSettings): void {
    saved = settings;
    ({ update_repo: source, auto_update_check: daily } = sourceForm(settings));
  }

  onMount(() => {
    getHubSettings(http).then(show, () => undefined);
  });

  async function save(fields: HubSettingsChange): Promise<void> {
    saving = true;
    try {
      show(await saveHubSettings(http, fields));
      appSnackbar().show(t('hub_page.saved'));
    } catch (failure) {
      if (saved) daily = sourceForm(saved).auto_update_check;
      appSnackbar().show(t('hub_page.save_failed', { error: errorMessage(failure) }));
    } finally {
      saving = false;
    }
  }
</script>

{#if saved}
  <SectionLabel label={t('hub_page.source')} />
  <TextField
    type="url"
    label={t('hub_page.source_address')}
    hint={t('hub_page.source_hint')}
    error={error && t(error)}
    placeholder={saved.update_repo_default}
    autocomplete="off"
    disabled={saving}
    bind:value={source}
  />
  {#if change !== null}
    <p class="note">{t('update.source_pending')}</p>
  {/if}
  <div class="actions">
    <Button
      variant="tonal"
      loading={saving}
      disabled={change === null || Boolean(error)}
      onclick={() => void save({ update_repo: change ?? '' })}
    >
      {t('updates.save_source')}
    </Button>
  </div>
  {#if saved.auto_update_check !== undefined}
    <SwitchRow
      label={t('update.auto_check')}
      description={t('update.auto_check_hint')}
      disabled={saving}
      bind:checked={daily}
      onchange={(checked) => void save({ auto_update_check: checked })}
    />
  {/if}
{/if}

<style>
  .actions {
    display: flex;
    justify-content: flex-end;
    margin-block: var(--space-3);
  }

  .note {
    margin: var(--space-2) 0 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
