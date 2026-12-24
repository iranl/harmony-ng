<script lang="ts">
  import refreshIcon from '@phosphor-icons/core/assets/regular/arrows-clockwise.svg?raw';
  import imagesIcon from '@phosphor-icons/core/assets/regular/images.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import { onMount, tick } from 'svelte';
  import Button from '../../lib/components/Button.svelte';
  import Dialog from '../../lib/components/Dialog.svelte';
  import EmptyState from '../../lib/components/EmptyState.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import IconButton from '../../lib/components/IconButton.svelte';
  import type { IconPickerHttp } from '../../lib/components/IconPicker.svelte';
  import ListGroup from '../../lib/components/ListGroup.svelte';
  import ScreenTitle from '../../lib/components/ScreenTitle.svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { appSnackbar, type SnackbarService } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import { getRouter } from '../../lib/router/router.svelte';
  import {
    deleteActivity,
    getActivities,
    isPowerOffEntry,
    POWER_OFF_ID,
    saveActivity,
  } from '../../lib/services/activities';
  import {
    getActivityControl,
    type ActivityControl,
  } from '../../lib/services/activity-control.svelte';
  import { appHubHttp, appInventory, appSession } from '../../lib/services/app-hub';
  import { followConfigChanges } from '../../lib/services/config-changes.svelte';
  import type { InventoryStore } from '../../lib/services/inventory.svelte';
  import type { HubHttpClient } from '../../lib/services/http';
  import { getHub, type HubStore } from '../../lib/services/hub.svelte';
  import type { SessionStore } from '../../lib/services/session.svelte';
  import type { ActivitiesResponse, Activity, ActivityStateCode } from '../../lib/services/types';
  import { moveItem } from '../../lib/util/list';
  import { expandedWindow } from '../remote/wide-window.svelte';
  import CatalogMatchSheet from '../icons/CatalogMatchSheet.svelte';
  import { buttonsPath, remoteToEdit } from '../settings/remotes/remote-page';
  import ActivityIconPicker from './ActivityIconPicker.svelte';
  import ActivityRow, { type ActivityAction } from './ActivityRow.svelte';
  import CurrentActivityCard from './CurrentActivityCard.svelte';
  import { draftFromActivity, saveRequest } from './draft';
  import { deviceNames, inOrder, reorder } from './list';
  import PowerOffRow from './PowerOffRow.svelte';
  import { hasStepRules } from './step-rules';
  import TransitionSimulator from './TransitionSimulator.svelte';

  /**
   * The Activities tab (docs/UI_DESIGN.md 7.4, docs/UI_INVENTORY.md 6.01 to 6.06 and 6.15 to
   * 6.17): what runs, every activity with Run or Turn off, and for admins the way to create,
   * edit, duplicate, reorder, re-icon and delete them. The `user` role runs them only. Starts and
   * power offs go through the app's activity control, as on the Remote tab: the activity banner
   * follows them and reports a refusal, with Retry. The transition preview, for every role as in
   * the legacy page, closes the screen. On an expanded window a row shows its main actions as
   * icons; elsewhere they are all in its menu.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'get' | 'post'> & IconPickerHttp;
    hub?: Pick<
      HubStore,
      'activityState' | 'configChanged' | 'staleFiles' | 'markFresh' | 'rfStatus'
    > &
      Partial<Pick<HubStore, 'snapshot'>>;
    session?: Pick<SessionStore, 'role'>;
    snackbar?: SnackbarService;
    inventory?: Pick<InventoryStore, 'devices' | 'follow' | 'load'>;
    control?: Pick<ActivityControl, 'startActivity' | 'powerOff'>;
    /** Whether the rows have room for their actions. */
    expanded?: { readonly current: boolean };
  }

  let {
    http = appHubHttp,
    hub = getHub(),
    session = appSession(),
    snackbar = appSnackbar(),
    inventory = appInventory(),
    control = getActivityControl(),
    expanded = expandedWindow(),
  }: Props = $props();

  const router = getRouter();
  const paths = {
    refresh: phosphorPaths(refreshIcon),
    plus: phosphorPaths(plusIcon),
    images: phosphorPaths(imagesIcon),
  };
  let matching = $state(false);

  let activities = $state<Activity[] | null>(null);
  /** The state the list came with, until the event stream gives a newer one. */
  let listed = $state<{ id: string; state: ActivityStateCode }>({ id: POWER_OFF_ID, state: 0 });
  let failed = $state(false);
  /** The changes sent to the Hub or waiting for their turn: one runs at a time (`act`). */
  let pending = $state(0);
  let queue = Promise.resolve();
  const busy = $derived(pending > 0);
  /** The ids in the order the user moved them to, until the Hub has stored it. */
  let wanted = $state.raw<string[] | null>(null);
  let deleting = $state<Activity | null>(null);
  let iconFor = $state<Activity | null>(null);
  const remote = $derived(remoteToEdit(hub.rfStatus));

  // Signed-in users and open Hubs can edit; the user role runs activities only (6.17).
  const devices = $derived(inventory.devices ?? []);
  const canEdit = $derived(session.role !== 'user');
  const stored = $derived((activities ?? []).filter((activity) => !isPowerOffEntry(activity)));
  const entries = $derived(wanted ? inOrder(stored, wanted) : stored);
  const powerOffEntry = $derived((activities ?? []).find(isPowerOffEntry) ?? null);
  const currentId = $derived(hub.activityState?.activity ?? listed.id);
  const stateCode = $derived(hub.activityState?.state ?? listed.state);
  const current = $derived(
    stateCode === 0 ? null : (entries.find((activity) => activity.id === currentId) ?? null),
  );
  const queuedId = $derived(hub.activityState?.queued ?? null);
  const queued = $derived(
    queuedId === POWER_OFF_ID
      ? t('activities.power_off')
      : (entries.find((activity) => activity.id === queuedId)?.name ?? null),
  );

  async function read(): Promise<ActivitiesResponse> {
    try {
      return await getActivities(http);
    } catch (error) {
      failed = true;
      throw error;
    }
  }

  function show(list: ActivitiesResponse): void {
    activities = list.activities;
    listed = { id: list.currentId ?? POWER_OFF_ID, state: list.state ?? 0 };
    failed = false;
  }

  const load = async (): Promise<void> => show(await read());

  // svelte-ignore state_referenced_locally
  followConfigChanges({ files: ['activities'], dirty: () => false, read, show, hub });
  // svelte-ignore state_referenced_locally
  inventory.follow();
  onMount(() => void load().catch(() => undefined));

  // The browser drops the focus of a row it moves: give it back, so that a button pressed again
  // moves the same activity.
  $effect.pre(() => {
    void entries;
    const focused = document.activeElement;
    void tick().then(() => {
      if (document.activeElement === document.body && focused instanceof HTMLElement)
        focused.focus();
    });
  });

  function reason(error: unknown): string {
    return error instanceof Error ? error.message : String(error);
  }

  /**
   * Runs one change on the Hub once the ones before it are over, then `done` with its answer. A
   * failure says what and why, and Retry runs the whole of it again, `done` included.
   */
  function act<T>(
    run: () => Promise<T>,
    failure: (why: string) => string,
    done?: (answer: T) => void,
  ): Promise<void> {
    pending += 1;
    queue = queue.then(async () => {
      try {
        const answer = await run();
        done?.(answer);
      } catch (error) {
        snackbar.show(failure(reason(error)), {
          action: { label: t('actions.retry'), onclick: () => void act(run, failure, done) },
        });
      } finally {
        pending -= 1;
      }
    });
    return queue;
  }

  /** Reads the list and the devices again; a failure over the list shown says so, with Retry. */
  function refresh(): void {
    void inventory.load();
    // A first read that failed already shows its error, with Retry, in place of the list.
    if (activities === null) void load().catch(() => undefined);
    else void act(load, (why) => t('activities.refresh_failed', { reason: why }));
  }

  const turnOff = (): void => void control.powerOff();

  const saveFailed = (why: string): string => t('activities.save_failed', { reason: why });

  /** Saves the changes, then reads back what the Hub stored, also after a failure half-way. */
  async function save(
    changes: Array<{ activity: Activity; patch: { order?: number; icon?: string } }>,
  ): Promise<void> {
    try {
      for (const { activity, patch } of changes) {
        // A Retry runs after the list was read back: it saves what the Hub stores now.
        const latest = activities?.find((each) => each.id === activity.id) ?? activity;
        await saveActivity(http, { ...saveRequest(draftFromActivity(latest)), ...patch });
      }
    } finally {
      await load().catch(() => undefined);
    }
  }

  /**
   * Moves the activity one place up (-1) or down (+1), shown at once. The moves made while the
   * Hub stores an earlier one are saved together after it.
   */
  function move(activity: Activity, delta: -1 | 1): void {
    const ids = entries.map(({ id }) => id);
    const index = ids.indexOf(activity.id);
    const saving = wanted !== null;
    wanted = moveItem(ids, index, index + delta);
    if (!saving) saveOrder(wanted);
  }

  function saveOrder(order: string[]): void {
    void act(async () => {
      // On a Retry the rows are back in the Hub's order: show the wanted one again.
      wanted ??= order;
      try {
        do {
          order = wanted;
          // Not `stored` and `entries`: a `$derived` goes stale once the user has left the page.
          const list = (activities ?? []).filter((each) => !isPowerOffEntry(each));
          await save(
            reorder(list, inOrder(list, order)).map(({ activity, order }) => ({
              activity,
              patch: { order },
            })),
          );
        } while (wanted !== order);
      } finally {
        order = wanted;
        wanted = null;
      }
    }, saveFailed);
  }

  async function setIcon(key: string): Promise<void> {
    const activity = iconFor;
    iconFor = null;
    if (!activity || key === activity.icon) return;
    await act(
      () => save([{ activity, patch: { icon: key } }]),
      saveFailed,
      () => snackbar.show(t('activities.icon_saved', { name: activity.name })),
    );
  }

  async function confirmDelete(): Promise<void> {
    const activity = deleting;
    deleting = null;
    if (!activity) return;
    await act(
      async () => {
        try {
          await deleteActivity(http, activity.id);
        } finally {
          await load().catch(() => undefined);
        }
      },
      (why) => t('activities.delete_failed', { name: activity.name, reason: why }),
      () => snackbar.show(t('activities.deleted', { name: activity.name })),
    );
  }

  function onaction(activity: Activity, action: ActivityAction): void {
    const path = encodeURIComponent(activity.id);
    if (action === 'edit') void router.navigate(`/activities/${path}/edit`);
    else if (action === 'duplicate') void router.navigate(`/activities/new/${path}`);
    else if (action === 'buttons') {
      if (remote) void router.navigate(buttonsPath(remote.slot, activity.id));
    } else if (action === 'icon') iconFor = activity;
    else if (action === 'up' || action === 'down') move(activity, action === 'up' ? -1 : 1);
    else deleting = activity;
  }
</script>

<ScreenTitle title={t('nav.activities')}>
  {#snippet action()}
    <div class="title-actions">
      <IconButton aria-label={t('activities.refresh')} variant="ghost" onclick={refresh}>
        {#snippet icon()}<Icon paths={paths.refresh} size={20} />{/snippet}
      </IconButton>
      {#if canEdit && (activities?.length ?? 0) > 0}
        <IconButton
          aria-label={t('icons.match_open')}
          variant="ghost"
          onclick={() => (matching = true)}
        >
          {#snippet icon()}<Icon paths={paths.images} size={20} />{/snippet}
        </IconButton>
      {/if}
      {#if canEdit}
        <IconButton
          aria-label={t('activities.new')}
          onclick={() => void router.navigate('/activities/new')}
        >
          {#snippet icon()}<Icon paths={paths.plus} size={20} />{/snippet}
        </IconButton>
      {/if}
    </div>
  {/snippet}
</ScreenTitle>

{#if failed && activities === null}
  <EmptyState message={t('activities.load_failed')}>
    {#snippet action()}
      <Button variant="tonal" onclick={() => void load().catch(() => undefined)}>
        {t('actions.retry')}
      </Button>
    {/snippet}
  </EmptyState>
{:else if activities !== null}
  <div class="screen">
    <CurrentActivityCard
      activity={current}
      state={stateCode}
      devices={current ? deviceNames(current, devices) : []}
      {queued}
      {busy}
      onopenremote={() => void router.navigate('/remote')}
      onturnoff={turnOff}
    />

    {#if entries.length === 0}
      <EmptyState message={t('activities.empty')}>
        {#snippet action()}
          {#if canEdit}
            <Button onclick={() => void router.navigate('/activities/new')}>
              {t('activities.create')}
            </Button>
          {/if}
        {/snippet}
      </EmptyState>
    {:else}
      <section>
        <SectionLabel id="activities-label" label={t('activities.list')} />
        <ListGroup labelledby="activities-label">
          {#each entries as activity, index (activity.id)}
            <ActivityRow
              {activity}
              {devices}
              running={activity.id === currentId && stateCode !== 0}
              {busy}
              {canEdit}
              expanded={expanded.current}
              hasRemote={remote !== undefined}
              first={index === 0}
              last={index === entries.length - 1}
              onstart={() => void control.startActivity(activity.id)}
              onturnoff={turnOff}
              onaction={(action) => onaction(activity, action)}
            />
          {/each}
        </ListGroup>
      </section>
    {/if}

    <PowerOffRow
      entry={powerOffEntry}
      {busy}
      idle={stateCode === 0}
      {canEdit}
      expanded={expanded.current}
      onturnoff={turnOff}
      onedit={() => void router.navigate(`/activities/${POWER_OFF_ID}/edit`)}
    />

    <TransitionSimulator {activities} {devices} rules={hasStepRules(hub)} />
  </div>
{/if}

<Dialog
  open={deleting !== null}
  destructive
  title={t('activities.delete_title', { name: deleting?.name ?? '' })}
  message={t('activities.delete_message')}
  confirmLabel={t('actions.delete')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void confirmDelete()}
  oncancel={() => (deleting = null)}
/>

<Sheet
  open={iconFor !== null}
  title={t('activities.change_icon')}
  closeLabel={t('actions.close')}
  onclose={() => (iconFor = null)}
>
  {#if iconFor}
    <ActivityIconPicker
      label={t('activities.change_icon')}
      value={iconFor.icon ?? ''}
      activity={iconFor}
      onchange={(key) => void setIcon(key)}
      {http}
    />
  {/if}
</Sheet>

{#if matching}
  <CatalogMatchSheet
    open={matching}
    kind="activity"
    items={entries.map(({ id, name, icon }) => ({ id, name, icon }))}
    save={async (id, filename) => {
      const activity = activities?.find((each) => each.id === id);
      if (activity) await save([{ activity, patch: { icon: filename } }]);
    }}
    onclose={() => (matching = false)}
  />
{/if}

<style>
  .screen {
    display: flex;
    flex-direction: column;
    gap: var(--space-5);
  }

  .title-actions {
    display: flex;
    gap: var(--space-2);
  }

  .screen :global(.power) {
    background: var(--power-container);
    color: var(--on-power-container);
  }
</style>
