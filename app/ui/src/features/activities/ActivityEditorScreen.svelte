<script lang="ts">
  import menuIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
  import { onDestroy, tick, untrack } from 'svelte';
  import Banner from '../../lib/components/Banner.svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import type { IconPickerHttp } from '../../lib/components/IconPicker.svelte';
  import Menu from '../../lib/components/Menu.svelte';
  import {
    appSnackbar,
    showFailure,
    type SnackbarService,
  } from '../../lib/components/snackbar.svelte.js';
  import WizardFrame from '../../lib/components/WizardFrame.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { getRouter, guardUnsavedChanges } from '../../lib/router/router.svelte';
  import type { ScreenProps } from '../../lib/router/routes';
  import { deleteActivity, getActivities, POWER_OFF_ID } from '../../lib/services/activities';
  import { appHubHttp, appInventory } from '../../lib/services/app-hub';
  import { followConfigChanges } from '../../lib/services/config-changes.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { Activity, Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { buttonsPath, remoteToEdit } from '../settings/remotes/remote-page';
  import { useTopBar } from '../shell/top-bar.svelte';
  import {
    checkDraft,
    draftChanged,
    draftFromActivity,
    hasNewWarning,
    inputCount,
    proposeInputs,
    withoutProposed,
    type ActivityDraft,
    type DraftProblem,
    type ProposedInputs,
  } from './draft';
  import { ActivityButtons } from './editor/activity-buttons.svelte';
  import ButtonsStep from './editor/ButtonsStep.svelte';
  import DevicesStep from './editor/DevicesStep.svelte';
  import InputsStep from './editor/InputsStep.svelte';
  import { appLiveTest, type LiveTest } from './editor/live-test.svelte';
  import NameStep from './editor/NameStep.svelte';
  import ReviewStep from './editor/ReviewStep.svelte';
  import { openDraft, saveDraft } from './editor/persist';
  import { problemText } from './editor/problems';
  import SequencesStep from './editor/SequencesStep.svelte';
  import { STEP_TITLES, wizardSteps, type SequenceId, type StepId } from './editor/steps';
  import { hasStepConditions } from './conditions';
  import { hasStepRules } from './step-rules';

  /**
   * The activity editor (docs/UI_DESIGN.md 7.4 and 10.2, docs/UI_INVENTORY.md 6.07 to 6.10,
   * 6.14, 6.15): a wizard for a new activity (`/activities/new`), a copy
   * (`/activities/new/:from`) or an existing one (`/activities/:id/edit`, every step open and with
   * Save: a new one's inputs and keys are proposed on the way, so it goes through them all). The
   * turn-on and turn-off steps follow from the devices and inputs; the Steps step adds to them.
   * The Power Off entry (`/activities/-1/edit`) has its steps only. The top bar's menu has what is
   * done with an activity as a whole: Duplicate, the remote's buttons and Delete.
   */
  interface Props extends ScreenProps {
    http?: Pick<HubHttpClient, 'get' | 'post'> & IconPickerHttp;
    hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh' | 'rfStatus'> &
      Partial<Pick<HubStore, 'snapshot'>>;
    snackbar?: SnackbarService;
    inventory?: Pick<InventoryStore, 'devices' | 'error' | 'follow' | 'load'>;
    /** The app's, so a test still running keeps the button off in a later editor. */
    liveTest?: Pick<LiveTest, 'running' | 'waiting' | 'run'>;
  }

  let {
    params,
    http = appHubHttp,
    hub = getHub(),
    snackbar = appSnackbar(),
    inventory = appInventory(),
    liveTest = appLiveTest(),
  }: Props = $props();

  const router = getRouter();
  // svelte-ignore state_referenced_locally
  const buttons = new ActivityButtons(http);
  const editId = $derived(params.id);
  const powerOff = $derived(editId === POWER_OFF_ID);
  const steps = $derived(wizardSteps(powerOff));
  /** An activity the Hub has (Power Off too), which any step can save. */
  const editing = $derived(editId !== undefined);

  const devices = $derived<Device[]>([...(inventory.devices ?? [])]);
  let saved = $state<ActivityDraft | null>(null);
  let draft = $state<ActivityDraft | null>(null);
  let missing = $state(false);
  let failed = $state(false);
  let current = $state(0);
  let reached = $state(0);
  /** Next or Save was refused by what the current step has wrong, which is then said. */
  let tried = $state(false);
  /** The tab of the Steps step. */
  let sequence = $state<SequenceId>('start');
  let saving = $state(false);
  /** Why the Hub refused the save or the delete, and how the error banner says it. */
  let saveError = $state<{ reason: string; say: (reason: string) => string } | null>(null);
  let confirmingDelete = $state(false);
  let stepElement = $state<HTMLElement>();
  /** The inputs proposed since the activity was opened, for Undo; null when none were. */
  let proposed = $state.raw<ProposedInputs | null>(null);
  let proposedFor: string | null = null;
  /**
   * Counts the addresses opened, and the editor's end: a read started for an earlier one is
   * dropped, and a save or delete answers in a snackbar only (see write()).
   */
  let opening = 0;

  const step = $derived<StepId>(steps[current]);
  const changed = $derived(
    draft !== null && saved !== null && (draftChanged(draft, saved) || buttons.changed),
  );
  const rules = $derived(hasStepRules(hub));
  const conditions = $derived(hasStepConditions(hub));
  const problems = $derived(draft ? checkDraft(draft, inventory.devices, rules) : []);
  /** The first problem that keeps the activity from being saved. */
  const blocking = $derived(problems.find((problem) => problem.level === 'error'));
  const nameMissing = $derived(step === 'name' && (draft?.name.trim() ?? '') === '');

  // A save in flight still holds the changes: the RF banner keeps Push back until the Hub has them.
  guardUnsavedChanges(() => changed, { holdsPush: true });

  /** Edits a copy of `from`, which stays as it was to tell what changed. */
  function edit(from: ActivityDraft): void {
    saved = from;
    draft = structuredClone($state.snapshot(from)) as ActivityDraft;
  }

  /** The Hub's activities, read for the address opened as `address`. */
  interface Read {
    readonly address: number;
    readonly activities: Activity[];
  }

  async function read(): Promise<Read> {
    const address = opening;
    try {
      return { address, activities: (await getActivities(http)).activities };
    } catch (error) {
      if (address === opening) failed = true;
      throw error;
    }
  }

  function show({ address, activities }: Read): void | false {
    if (address !== opening) return false;
    const opened = openDraft(activities, params);
    missing = opened === null;
    failed = false;
    // A copy or a new activity is not on the Hub: a change made there leaves it as it is.
    if (opened && (saved === null || editId !== undefined)) {
      edit(opened);
      if (editId !== undefined) reached = steps.length - 1;
    }
  }

  const load = async (): Promise<void> => void show(await read());

  // The shell keeps this screen when only the address's activity changes (another edit, a
  // duplicate): each address opens afresh. Leaving unsaved changes was already confirmed.
  // Before the page is drawn: Power Off has fewer steps than the one that may be open.
  $effect.pre(() => {
    void [params.id, params.from];
    untrack(() => {
      opening += 1;
      // A save still running belongs to the address before: its answer leaves this one alone.
      saving = false;
      saved = draft = proposed = saveError = null;
      proposedFor = null;
      buttons.reset();
      missing = failed = tried = false;
      current = reached = 0;
      sequence = 'start';
      void load().catch(() => undefined);
    });
  });

  // svelte-ignore state_referenced_locally
  const configChanges = followConfigChanges({
    files: ['activities'],
    dirty: () => changed,
    read,
    show,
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
    const proposal = proposeInputs(draft, devices);
    if (proposal.proposed.size === 0) return;
    // Undo takes back every proposal, not only the last one.
    proposed = new Map([...(proposed ?? []), ...proposal.proposed]);
    draft.startSequence = proposal.startSequence;
  }

  function undoProposal(): void {
    if (draft && proposed) draft.startSequence = withoutProposed(draft, proposed, devices);
    proposed = null;
  }

  function open(index: number): void {
    if (steps[index] === 'inputs') proposeOnce();
    if (index !== current) {
      tried = false;
      sequence = 'start';
    }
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

  /** The step that solves a problem which stops the save. Power Off has no name step. */
  function stepOf(problem: DraftProblem): StepId {
    return problem.code === 'name_missing' && !powerOff ? 'name' : 'sequences';
  }

  /** Moves to the field that solves a problem, once its step is drawn. */
  async function reveal({ step: position }: DraftProblem): Promise<void> {
    await tick();
    // The sequence's own list: the branches of an If step have lists of their own.
    const missing = `[role='tabpanel'] > ol.steps > li:nth-child(${position}) [data-missing='true']`;
    const field = stepElement?.querySelector<HTMLElement>(
      // `[tabindex]`: a text that says what is missing, where there is no field for it.
      position ? `${missing} :is(select, button), ${missing}[tabindex]` : '[aria-invalid="true"]',
    );
    // In the middle: the bar covers more of the page once it says the problem.
    field?.scrollIntoView({ block: 'center' });
    field?.focus({ preventScroll: true });
  }

  /**
   * Save, on any step of an existing activity. What Review would have shown is not skipped: a
   * problem that stops the save opens its step at the field to change, and a warning the changes
   * brought opens Review.
   */
  function saveNow(event: MouseEvent): void {
    // The second click of a double click would save past the warning the first one opened.
    if (!draft || !saved || saving || event.detail > 1) return;
    saveError = null;
    if (blocking) {
      open(steps.indexOf(stepOf(blocking)));
      sequence = blocking.sequence ?? 'start';
      tried = true;
      void reveal(blocking);
    } else if (step !== 'review' && hasNewWarning(draft, saved, inventory.devices, rules)) {
      open(steps.indexOf('review'));
    } else {
      void save();
    }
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
      if (address === opening) saveError = { reason: errorMessage(error), say: told.refused };
      else showFailure(snackbar, told.failure(errorMessage(error)));
    } finally {
      if (address === opening) saving = false;
    }
  }

  async function save(): Promise<void> {
    if (!draft || blocking || saving) return;
    const changes = draft;
    // What the Hub stored is the new starting point. The keys, taken now (the user may open
    // another activity before the answer), go to the remotes after it: a new one has no id before.
    const keys = buttons.plan(changes, devices);
    await write(
      async () => {
        const stored = await saveDraft(http, changes);
        await keys.apply(stored.id);
        return draftFromActivity(stored);
      },
      {
        done: (stored) => keys.message(stored.name),
        refused: (why) => t('activity_editor.save_failed', { reason: why }),
        failure: (why) => t('activities.save_failed_named', { name: changes.name, reason: why }),
      },
    );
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

  const menuPaths = phosphorPaths(menuIcon);
  const remote = $derived(remoteToEdit(hub.rfStatus));
  /** What the menu does; an activity being saved is not to be left or deleted meanwhile. */
  const whole = $derived([
    { id: 'duplicate', label: t('activities.duplicate'), disabled: saving },
    ...(remote ? [{ id: 'buttons', label: t('screen.remote_buttons'), disabled: saving }] : []),
    { id: 'delete', label: t('actions.delete'), disabled: saving },
  ]);
  useTopBar(() => ({ menu: editing && !powerOff && saved ? menu : undefined }));

  function onmenu(id: string): void {
    if (editId === undefined) return;
    if (id === 'delete') confirmingDelete = true;
    else if (id === 'duplicate')
      void router.navigate(`/activities/new/${encodeURIComponent(editId)}`);
    else if (remote) void router.navigate(buttonsPath(remote.slot, editId));
  }

  // Past the last step there is none to name: the button saves.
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
  <WizardFrame
    label={t('activity_editor.steps')}
    counter={t('activity_editor.step_counter', { step: current + 1, total: steps.length })}
    steps={steps.map((id) => ({ id, label: t(STEP_TITLES[id].label) }))}
    {current}
    reachable={reached}
    onselect={open}
    question={t(STEP_TITLES[step].question)}
    help={t(
      powerOff && step === 'sequences' ? 'activity_editor.power_off_help' : STEP_TITLES[step].help,
    )}
  >
    {#snippet top()}
      {#if inventory.devices === null && inventory.error}
        <Banner
          tone="error"
          message={t('activity_editor.devices_failed')}
          action={{ label: t('actions.retry'), onclick: () => void inventory.load() }}
        />
      {/if}
    {/snippet}

    {#if proposed !== null && (step === 'inputs' || step === 'review')}
      <Banner
        message={t('activity_editor.proposed', inputCount(draft, devices))}
        action={{ label: t('activity_editor.undo'), onclick: undoProposal }}
      />
    {/if}

    <!-- Off while saving: the editor closes on the answer, which would lose a later edit. -->
    <fieldset disabled={saving} bind:this={stepElement}>
      {#if step === 'name'}
        <NameStep bind:draft showErrors={tried} {http} />
      {:else if step === 'devices'}
        <DevicesStep bind:draft {devices} />
      {:else if step === 'inputs'}
        <InputsStep bind:draft {devices} />
      {:else if step === 'buttons'}
        <ButtonsStep {buttons} {draft} {devices} rfStatus={hub.rfStatus} />
      {:else if step === 'sequences'}
        <SequencesStep
          bind:draft
          {devices}
          {powerOff}
          {liveTest}
          bind:selected={sequence}
          {rules}
          {conditions}
        />
      {:else}
        <ReviewStep
          {draft}
          {devices}
          {problems}
          {powerOff}
          {buttons}
          onopen={(id) => open(steps.indexOf(id))}
        />
      {/if}
    </fieldset>

    {#snippet start()}
      <!-- In the bar, in sight of Save wherever a long step is scrolled to. -->
      {#if configChanges.changedElsewhere}
        <Banner
          tone="warning"
          message={t('activity_editor.changed_elsewhere')}
          action={{
            label: t('activity_editor.reload'),
            onclick: () => void configChanges.reload().catch(() => undefined),
          }}
        />
      {/if}
      {#if editing && tried && blocking && step === stepOf(blocking)}
        <Banner tone="error" message={problemText(blocking, powerOff)} />
      {:else if saveError}
        <Banner tone="error" message={saveError.say(saveError.reason)} />
      {/if}
    {/snippet}
    {#snippet actions()}
      {#if current > 0}
        <Button variant="outlined" disabled={saving} onclick={() => open(current - 1)}>
          {t('actions.back')}
        </Button>
      {/if}
      {#if editing}
        {#if nextStep}
          <Button variant="outlined" disabled={saving} aria-label={nextLabel} onclick={next}>
            {@render label(t('activity_editor.next_short'), nextLabel)}
          </Button>
        {/if}
        <Button
          loading={saving}
          disabled={!changed || (step === 'review' && blocking !== undefined)}
          aria-label={t('activity_editor.save_changes')}
          onclick={saveNow}
          onkeydown={(event) => {
            // Enter held down is one press, as a double click is one click.
            if (event.repeat) event.preventDefault();
          }}
        >
          {@render label(t('actions.save'), t('activity_editor.save_changes'))}
        </Button>
      {:else}
        <Button
          loading={saving}
          disabled={step === 'review' && blocking !== undefined}
          onclick={next}
        >
          {nextLabel}
        </Button>
      {/if}
    {/snippet}
  </WizardFrame>
{/if}

{#snippet menu()}
  <Menu label={t('activities.more', { name: saved?.name ?? '' })} items={whole} onselect={onmenu}>
    {#snippet trigger()}<Icon paths={menuPaths} />{/snippet}
  </Menu>
{/snippet}

<!-- Short on a phone, where Back, Next and Save share a line. -->
{#snippet label(short: string, long: string)}
  <span class="short">{short}</span>
  <span class="long">{long}</span>
{/snippet}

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
  /* Only there to switch the step off: its parts are laid out by the wizard. */
  fieldset {
    display: contents;
  }

  .long {
    display: none;
  }

  @media (min-width: 840px) {
    .short {
      display: none;
    }

    .long {
      display: inline;
    }
  }
</style>
