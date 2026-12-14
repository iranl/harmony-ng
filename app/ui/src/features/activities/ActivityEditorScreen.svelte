<script lang="ts">
  import { onDestroy, untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import {
    appSnackbar,
    keepSnackbarAbove,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import WizardSteps from '../../lib/components/WizardSteps.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { getRouter, guardUnsavedChanges } from '../../lib/router/router.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import { deleteActivity, getActivities, POWER_OFF_ID } from '../../lib/services/activities';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import { followConfigChanges } from '../../lib/services/config-changes.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { ActivityStep, Device } from '../../lib/services/types';
  import {
    checkDraft,
    draftChanged,
    draftFromActivity,
    inputCount,
    proposeInputs,
    type ActivityDraft,
  } from './draft';
  import DevicesStep from './editor/DevicesStep.svelte';
  import InputsStep from './editor/InputsStep.svelte';
  import NameStep from './editor/NameStep.svelte';
  import ReviewStep from './editor/ReviewStep.svelte';
  import { openDraft, saveDraft } from './editor/persist';
  import SequencesStep from './editor/SequencesStep.svelte';
  import { STEP_TITLES, wizardSteps, type StepId } from './editor/steps';

  /**
   * The activity editor (docs/UI_DESIGN.md 7.4 and 10.2, docs/UI_INVENTORY.md 6.07 to 6.10,
   * 6.14, 6.15): a wizard for a new activity (`/activities/new`), a copy
   * (`/activities/new/:from`) or an existing one (`/activities/:id/edit`, every step open). The
   * turn-on and turn-off steps follow from the devices and inputs; Review's "Advanced" entry
   * opens them in the sequence editor. The Power Off entry (`/activities/-1/edit`) has its steps
   * only.
   */
  interface Props extends ScreenProps {
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
    snackbar?: SnackbarService;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'follow' | 'load'>;
  }

  let {
    params,
    http = appHubHttp,
    hub = getHub(),
    snackbar = appSnackbar(),
    inventory = appInventory(),
  }: Props = $props();

  const router = getRouter();
  const editId = $derived(params.id);
  const powerOff = $derived(editId === POWER_OFF_ID);
  const steps = $derived(wizardSteps(powerOff));

  const devices = $derived<Device[]>([...(inventory.devices ?? [])]);
  let saved = $state<ActivityDraft | null>(null);
  let draft = $state<ActivityDraft | null>(null);
  let missing = $state(false);
  let failed = $state(false);
  let current = $state(0);
  let reached = $state(0);
  let tried = $state(false);
  let saving = $state(false);
  /** Why the Hub refused the save or the delete, and how the error banner says it. */
  let saveError = $state<{ reason: string; say: (reason: string) => string } | null>(null);
  let confirmingDelete = $state(false);
  /** The sequence editor, opened from Review: not one of the wizard's steps. */
  let advanced = $state(false);
  /** The turn-on steps from before inputs were proposed, for Undo; null when none were. */
  let beforeProposal = $state<ActivityStep[] | null>(null);
  let proposedFor: string | null = null;
  /**
   * Counts the addresses opened, and the editor's end: a read started for an earlier one is
   * dropped, and a save or delete answers in a snackbar only (see write()).
   */
  let opening = 0;

  const step = $derived<StepId>(advanced ? 'sequences' : steps[current]);
  const changed = $derived(draft !== null && saved !== null && draftChanged(draft, saved));
  const problems = $derived(draft ? checkDraft(draft, inventory.devices) : []);
  const blocked = $derived(problems.some((problem) => problem.level === 'error'));
  const nameMissing = $derived(step === 'name' && (draft?.name.trim() ?? '') === '');

  // A save in flight still holds the changes: the RF banner keeps Push back until the Hub has them.
  guardUnsavedChanges(() => changed, { holdsPush: true });

  /** Edits a copy of `from`, which stays as it was to tell what changed. */
  function edit(from: ActivityDraft): void {
    saved = from;
    draft = structuredClone($state.snapshot(from)) as ActivityDraft;
  }

  async function load(): Promise<void> {
    const address = opening;
    try {
      const activities = (await getActivities(http)).activities;
      if (address !== opening) return;
      const opened = openDraft(activities, params);
      missing = opened === null;
      failed = false;
      // A copy or a new activity is not on the Hub: a change made there leaves it as it is.
      if (opened && (saved === null || editId !== undefined)) {
        edit(opened);
        if (editId !== undefined) reached = steps.length - 1;
      }
    } catch (error) {
      if (address === opening) failed = true;
      throw error;
    }
  }

  // The shell keeps this screen when only the address's activity changes (another edit, a
  // duplicate): each address opens afresh. Leaving unsaved changes was already confirmed.
  $effect(() => {
    void [params.id, params.from];
    untrack(() => {
      opening += 1;
      // A save still running belongs to the address before: its answer leaves this one alone.
      saving = false;
      saved = draft = beforeProposal = saveError = null;
      proposedFor = null;
      missing = failed = tried = advanced = false;
      current = reached = 0;
      void load().catch(() => undefined);
    });
  });

  // svelte-ignore state_referenced_locally
  const configChanges = followConfigChanges({
    files: ['activities'],
    dirty: () => changed,
    reload: load,
    hub,
  });
  // svelte-ignore state_referenced_locally
  inventory.follow();

  /** Proposes inputs once per set of devices, for an activity the Hub does not have yet. */
  function proposeOnce(): void {
    if (!draft || draft.id !== undefined) return;
    const key = draft.deviceIds.join('\n');
    if (key === proposedFor) return;
    proposedFor = key;
    const { startSequence, filled } = proposeInputs(draft, devices);
    if (filled === 0) return;
    // Undo goes back to the steps from before the first proposal, not the one before.
    beforeProposal ??= draft.startSequence;
    draft.startSequence = startSequence;
  }

  function undoProposal(): void {
    if (draft && beforeProposal) draft.startSequence = beforeProposal;
    beforeProposal = null;
  }

  function open(index: number): void {
    advanced = false;
    if (steps[index] === 'inputs') proposeOnce();
    current = index;
    reached = Math.max(reached, index);
  }

  function next(): void {
    if (nameMissing) {
      tried = true;
      return;
    }
    if (step === 'review') void save();
    else open(current + 1);
  }

  function reason(error: unknown): string {
    return error instanceof Error ? error.message : String(error);
  }

  // Gone, the editor shows no address: a save that answers then leaves the user where they went.
  onDestroy(() => (opening += 1));

  /**
   * Saves or deletes the activity of the current address. The answer edits this editor and leaves
   * it only while it still shows that address: the user may have gone elsewhere by Discard
   * meanwhile (another page, or another activity's editor), and is then told in a snackbar only,
   * a failure too. Leaving goes where the user asked while it ran (nothing is left to discard, so
   * the dialog closes on it), else back to the list.
   */
  async function write(
    request: () => Promise<ActivityDraft>,
    told: {
      /** The snackbar once the Hub has it. */
      done: (stored: ActivityDraft) => string;
      /** The banner of a refusal on the editor the user is on. */
      refused: (reason: string) => string;
      /** The snackbar of a refusal once the user is elsewhere. */
      failure: (reason: string) => string;
    },
  ): Promise<void> {
    const address = opening;
    saving = true;
    saveError = null;
    try {
      const stored = await request();
      snackbar.show(told.done(stored));
      if (address !== opening) return;
      edit(stored);
      if (router.leavePending) router.confirmLeave();
      else router.back('/activities');
    } catch (error) {
      if (address === opening) saveError = { reason: reason(error), say: told.refused };
      else showFailure(snackbar, told.failure(reason(error)));
    } finally {
      if (address === opening) saving = false;
    }
  }

  async function save(): Promise<void> {
    if (!draft || blocked || saving) return;
    const changes = draft;
    // What the Hub stored is the new starting point, with the id it gave a new activity.
    await write(async () => draftFromActivity(await saveDraft(http, changes)), {
      done: (stored) => t('activity_editor.saved', { name: stored.name }),
      refused: (why) => t('activity_editor.save_failed', { reason: why }),
      failure: (why) => t('activities.save_failed_named', { name: changes.name, reason: why }),
    });
  }

  async function remove(): Promise<void> {
    confirmingDelete = false;
    const id = draft?.id;
    if (!id || !saved) return;
    // The Hub knows the activity by the name it stored, not by an edit not saved yet.
    const { name } = saved;
    const deleted = $state.snapshot(draft) as ActivityDraft;
    const failure = (why: string) => t('activities.delete_failed', { name, reason: why });
    await write(
      async () => {
        await deleteActivity(http, id);
        return deleted;
      },
      {
        done: () => t('activities.deleted', { name }),
        refused: failure,
        failure,
      },
    );
  }

  // Past the last step there is none to name: the button saves (and Advanced shows none).
  const nextStep = $derived<StepId | undefined>(steps[current + 1]);
  const nextLabel = $derived(
    nextStep
      ? t('activity_editor.next', { step: t(STEP_TITLES[nextStep].label) })
      : t('activity_editor.save'),
  );
</script>

{#if missing}
  <EmptyState message={t('activity_editor.missing')}>
    {#snippet action()}
      <Button variant="tonal" onclick={() => router.back('/activities')}>
        {t('actions.back')}
      </Button>
    {/snippet}
  </EmptyState>
{:else if failed && draft === null}
  <EmptyState message={t('activities.load_failed')}>
    {#snippet action()}
      <Button variant="tonal" onclick={() => void load().catch(() => undefined)}>
        {t('actions.retry')}
      </Button>
    {/snippet}
  </EmptyState>
{:else if draft}
  <div class="editor">
    {#if inventory.devices === null && inventory.error}
      <Banner
        tone="error"
        message={t('activity_editor.devices_failed')}
        action={{ label: t('actions.retry'), onclick: () => void inventory.load() }}
      />
    {/if}
    {#if configChanges.changedElsewhere}
      <Banner
        tone="warning"
        message={t('activity_editor.changed_elsewhere')}
        action={{ label: t('activity_editor.reload'), onclick: () => void configChanges.reload() }}
      />
    {/if}

    <WizardSteps
      label={t('activity_editor.steps')}
      counter={t('activity_editor.step_counter', { step: current + 1, total: steps.length })}
      steps={steps.map((id) => ({ id, label: t(STEP_TITLES[id].label) }))}
      {current}
      reachable={reached}
      onselect={open}
    />

    <header class="question">
      <h2 class="title">{t(STEP_TITLES[step].question)}</h2>
      <p class="help">
        {t(
          powerOff && step === 'sequences'
            ? 'activity_editor.power_off_help'
            : STEP_TITLES[step].help,
        )}
      </p>
    </header>

    {#if beforeProposal !== null && (step === 'inputs' || step === 'review')}
      <Banner
        message={t('activity_editor.proposed', inputCount(draft, devices))}
        action={{ label: t('activity_editor.undo'), onclick: undoProposal }}
      />
    {/if}

    {#if step === 'name'}
      <NameStep bind:draft showErrors={tried} />
    {:else if step === 'devices'}
      <DevicesStep bind:draft {devices} />
    {:else if step === 'inputs'}
      <InputsStep bind:draft {devices} />
    {:else if step === 'sequences'}
      <SequencesStep bind:draft {devices} {powerOff} />
    {:else}
      <ReviewStep
        {draft}
        {devices}
        {problems}
        {powerOff}
        onopen={(id) => (steps.includes(id) ? open(steps.indexOf(id)) : (advanced = true))}
      />
    {/if}

    {#if saveError}
      <Banner tone="error" message={saveError.say(saveError.reason)} />
    {/if}

    <div class="bar" {@attach keepSnackbarAbove()}>
      {#if draft.id !== undefined && !powerOff && step === 'review'}
        <Button variant="text" disabled={saving} onclick={() => (confirmingDelete = true)}>
          {t('actions.delete')}
        </Button>
      {/if}
      <span class="spacer"></span>
      {#if advanced}
        <Button onclick={() => (advanced = false)}>{t('activity_editor.back_to_review')}</Button>
      {:else}
        {#if current > 0}
          <Button variant="outlined" disabled={saving} onclick={() => open(current - 1)}>
            {t('actions.back')}
          </Button>
        {/if}
        <Button loading={saving} disabled={step === 'review' && blocked} onclick={next}>
          {nextLabel}
        </Button>
      {/if}
    </div>
  </div>
{/if}

<Dialog
  open={confirmingDelete}
  destructive
  title={t('activities.delete_title', { name: saved?.name ?? '' })}
  message={t('activities.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void remove()}
  oncancel={() => (confirmingDelete = false)}
/>

<style>
  .editor {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .question {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  /* UI_DESIGN.md 10.2 asks 26 px, which section 4 has no size for: the nearest one, 24. */
  .title {
    margin: 0;
    font-size: var(--size-remote-title);
    font-weight: 500;
    line-height: 1.2;
    color: var(--text);
  }

  .help {
    margin: 0;
    color: var(--text-variant);
  }

  /* Back and Next stay in reach at the bottom of the page (docs/UI_DESIGN.md 10.2). */
  .bar {
    position: sticky;
    /* Above the shell's bottom bar, which a medium window keeps on a sub-page. */
    bottom: var(--shell-bottom-inset, 0px);
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-3);
    padding: var(--space-3) 0;
    border-top: 1px solid var(--divider);
    background: var(--canvas);
  }

  .spacer {
    flex: 1;
  }
</style>
