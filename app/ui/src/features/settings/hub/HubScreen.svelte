<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import Banner from '../../../lib/components/Banner.svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup from '../../../lib/components/RadioGroup.svelte';
  import SaveBar from '../../../lib/components/SaveBar.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../../lib/components/snackbar.svelte.js';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { followConfigChanges } from '../../../lib/services/config-changes.svelte';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { getHubSettings, saveHubSettings } from '../../../lib/services/hubSettings';
  import { rebootHub } from '../../../lib/services/system';
  import type { HubSettings } from '../../../lib/services/types';
  import { isRolledBack } from '../../../lib/services/update';
  import { errorMessage } from '../../../lib/util/errors';
  import { appHubUpdate, type HubUpdate } from '../../update/hub-update.svelte';
  import { offerMessage, rolledBackMessage } from '../../update/offer';
  import { hubIdleMessage } from '../updates/hub-state';
  import {
    formChanges,
    formErrors,
    hubForm,
    LED_MODES,
    NIGHT_END,
    NIGHT_START,
    nightTimes,
    type HubForm,
  } from './hub-form';
  import { detectTimeZone, HUB_TIME_ZONES, timeZoneLabel } from './timezones';

  /**
   * Settings, Hub (docs/UI_DESIGN.md 7.6): name, time zone, time server, front light, the installed
   * version with a link to the Updates screen, and the restart.
   */
  interface Props {
    http?: Pick<HubHttpClient, 'get' | 'post'>;
    hub?: Pick<HubStore, 'configChanged' | 'staleFiles' | 'markFresh'>;
    update?: Pick<HubUpdate, 'status' | 'offer' | 'following' | 'rolledBack'>;
  }

  let { http = appHubHttp, hub = getHub(), update = appHubUpdate() }: Props = $props();

  let saved = $state.raw<HubSettings | null>(null);
  let form = $state<HubForm>({
    hub_name: '',
    timezone: '',
    ntp_server: '',
    led_mode: 'green',
    led_ack: false,
    led_night_enabled: false,
    led_night_start: NIGHT_START,
    led_night_end: NIGHT_END,
    parallel_activities: false,
  });
  let loadError = $state('');
  let saving = $state(false);
  let confirmRestart = $state(false);
  let detectNote = $state('');

  const changes = $derived(saved ? formChanges(form, saved) : {});
  const dirty = $derived(Object.keys(changes).length > 0);
  const errors = $derived(formErrors(form));
  const firstError = $derived(Object.values(errors)[0]);

  const timeZoneOptions = $derived([
    // A zone set elsewhere (a POSIX rule from the legacy UI) stays as it is until changed.
    ...(form.timezone && !HUB_TIME_ZONES.includes(form.timezone)
      ? [{ value: form.timezone, label: t('hub_page.timezone_other', { zone: form.timezone }) }]
      : []),
    ...HUB_TIME_ZONES.map((zone) => ({ value: zone, label: timeZoneLabel(zone) })),
  ]);

  const ledOptions = $derived(
    LED_MODES.map((mode) => ({ value: mode, label: t(`hub_page.led_${mode}`) })),
  );
  const nightNote = $derived(
    t(saved?.led_night_now && !dirty ? 'hub_page.led_night_now' : 'hub_page.led_night_hint'),
  );
  const nightStartOptions = $derived(
    nightTimes(form.led_night_start).map((time) => ({ value: time, label: time })),
  );
  const nightEndOptions = $derived(
    nightTimes(form.led_night_end).map((time) => ({ value: time, label: time })),
  );

  function show(settings: HubSettings): void {
    saved = settings;
    form = hubForm(settings);
  }

  async function read(): Promise<HubSettings> {
    loadError = '';
    try {
      return await getHubSettings(http);
    } catch (error) {
      loadError = errorMessage(error);
      throw error;
    }
  }

  const load = async (): Promise<void> => show(await read());

  guardUnsavedChanges(() => dirty, { saving: () => saving });
  const configChanges = followConfigChanges({
    files: ['settings'],
    dirty: () => dirty,
    read,
    show,
    hub: untrack(() => hub),
  });

  onMount(() => void load().catch(() => undefined));

  async function save(): Promise<void> {
    if (!saved || firstError) return;
    saving = true;
    try {
      // The answer is every setting as the Hub stored it: the form shows that.
      show(await saveHubSettings(http, changes));
      appSnackbar().show(t('hub_page.saved'));
    } catch (error) {
      appSnackbar().show(t('hub_page.save_failed', { error: errorMessage(error) }));
    } finally {
      saving = false;
    }
  }

  function detect(): void {
    const zone = detectTimeZone();
    if (zone) {
      form.timezone = zone;
      detectNote = t('hub_page.timezone_detected', { zone: timeZoneLabel(zone) });
    } else {
      detectNote = t('hub_page.timezone_unknown', {
        zone: Intl.DateTimeFormat().resolvedOptions().timeZone,
      });
    }
  }

  async function restart(): Promise<void> {
    confirmRestart = false;
    try {
      await rebootHub(http);
      appSnackbar().show(t('hub_page.restart_sent'));
    } catch (error) {
      appSnackbar().show(t('hub_page.restart_failed', { error: errorMessage(error) }));
    }
  }
</script>

{#if !saved}
  {#if loadError}
    <EmptyState message={t('hub_page.load_failed', { error: loadError })}>
      {#snippet action()}
        <Button onclick={() => void load().catch(() => undefined)}>{t('actions.retry')}</Button>
      {/snippet}
    </EmptyState>
  {:else}
    <p class="note" role="status">{t('app.loading')}</p>
  {/if}
{:else}
  {#if configChanges.changedElsewhere}
    <Banner
      tone="warning"
      message={t('hub_page.changed_elsewhere')}
      action={{
        label: t('hub_page.reload'),
        onclick: () => void configChanges.reload().catch(() => undefined),
      }}
    />
  {/if}

  <SectionLabel label={t('hub_page.general')} />
  <div class="fields">
    <TextField
      label={t('hub_page.name')}
      error={errors.hub_name && t(errors.hub_name)}
      autocomplete="off"
      disabled={saving}
      bind:value={form.hub_name}
    />
    <div>
      <SelectField
        label={t('hub_page.timezone')}
        options={timeZoneOptions}
        hint={detectNote || undefined}
        disabled={saving}
        bind:value={form.timezone}
      />
      <div class="inline-action">
        <Button size="small" variant="text" disabled={saving} onclick={detect}>
          {t('hub_page.timezone_detect')}
        </Button>
      </div>
    </div>
    <TextField
      label={t('hub_page.ntp')}
      hint={t('hub_page.ntp_hint')}
      error={errors.ntp_server && t(errors.ntp_server)}
      placeholder="pool.ntp.org"
      autocomplete="off"
      disabled={saving}
      bind:value={form.ntp_server}
    />
  </div>

  <SectionLabel label={t('hub_page.led')} />
  <RadioGroup
    label={t('hub_page.led')}
    options={ledOptions}
    disabled={saving}
    bind:value={form.led_mode}
  />
  <SwitchRow
    label={t('hub_page.led_ack')}
    description={t('hub_page.led_ack_hint')}
    disabled={saving || form.led_mode === 'off'}
    bind:checked={form.led_ack}
  />
  <!-- The night window (docs/HUB_LED.md): pairing and updates still use the light in it. An older
       Hub does not know it. -->
  {#if saved?.led_night_enabled !== undefined}
    <SwitchRow
      label={t('hub_page.led_night')}
      description={nightNote}
      disabled={saving || form.led_mode === 'off'}
      bind:checked={form.led_night_enabled}
    />
  {/if}
  {#if form.led_night_enabled && form.led_mode !== 'off'}
    <div class="fields">
      <SelectField
        label={t('hub_page.led_night_start')}
        options={nightStartOptions}
        disabled={saving}
        bind:value={form.led_night_start}
      />
      <SelectField
        label={t('hub_page.led_night_end')}
        options={nightEndOptions}
        error={errors.led_night_end && t(errors.led_night_end)}
        disabled={saving}
        bind:value={form.led_night_end}
      />
    </div>
  {/if}

  <!-- docs/API.md 4.4c. An older Hub does not know it. -->
  {#if saved?.parallel_activities !== undefined}
    <SectionLabel label={t('hub_page.activities')} />
    <SwitchRow
      label={t('hub_page.parallel')}
      description={t('hub_page.parallel_hint')}
      disabled={saving}
      bind:checked={form.parallel_activities}
    />
  {/if}

  <!-- Every update runs from the Updates screen, in order (docs/UI_DESIGN.md 10.2). -->
  <SectionLabel label={t('update.title')} id="software-label" />
  <ListGroup labelledby="software-label">
    <ListRow
      title={t('updates.installed', { version: update.status?.current_version ?? '' })}
      subtitle={update.following
        ? t('update.installing')
        : update.offer && !isRolledBack(update.offer)
          ? offerMessage(update.offer)
          : update.rolledBack
            ? rolledBackMessage(update.rolledBack)
            : hubIdleMessage(update.status)}
      href="#/settings/updates"
      chevron
    />
  </ListGroup>

  <SectionLabel label={t('hub_page.restart_title')} id="restart-label" />
  <ListGroup labelledby="restart-label">
    <ListRow title={t('hub_page.restart')} subtitle={t('hub_page.restart_hint')}>
      {#snippet trailing()}
        <Button
          size="small"
          variant="tonal"
          disabled={update.following}
          onclick={() => (confirmRestart = true)}
        >
          {t('hub_page.restart_action')}
        </Button>
      {/snippet}
    </ListRow>
  </ListGroup>

  <SaveBar
    label={t('actions.save')}
    {dirty}
    {saving}
    problem={firstError && t(firstError)}
    onsave={() => void save()}
  />
{/if}

<Dialog
  open={confirmRestart}
  destructive
  title={t('hub_page.restart_confirm_title')}
  message={t('hub_page.restart_confirm_message')}
  confirmLabel={t('hub_page.restart_action')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => void restart()}
  oncancel={() => (confirmRestart = false)}
/>

<style>
  .fields {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    margin-top: var(--space-4);
  }

  .inline-action {
    display: flex;
    justify-content: flex-end;
    margin-top: var(--space-1);
  }

  .note {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-body);
  }
</style>
