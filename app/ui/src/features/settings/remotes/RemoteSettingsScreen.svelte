<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import Dialog from '../../../lib/components/Dialog.svelte';
  import EmptyState from '../../../lib/components/EmptyState.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup, { type RadioOption } from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import {
    appSnackbar,
    keepSnackbarAbove,
    showFailure,
    type SnackbarService,
  } from '../../../lib/components/snackbar.svelte.js';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { LOCALES, t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { guardUnsavedChanges } from '../../../lib/router/router.svelte';
  import type { ScreenProps } from '../../../lib/router/routes';
  import { appHubHttp } from '../../../lib/services/app-hub';
  import { getHub, type HubStore } from '../../../lib/services/hub.svelte';
  import {
    getRemoteConfig,
    getRfStatus,
    saveRemoteConfig,
    type RfHttp,
  } from '../../../lib/services/rf';
  import type { RfRemoteConfig, RfStatus } from '../../../lib/services/types';
  import { errorMessage } from '../../../lib/util/errors';
  import {
    changedSettings,
    DOUBLE_PRESS_MS,
    FONT_SIZES,
    HOME_LAYOUTS,
    LONG_PRESS_MS,
    readRemoteSettings,
    REMOTE_LANGUAGES,
    REMOTE_THEMES,
    remoteConfigBody,
    SCREEN_TIMEOUTS,
    type ButtonBacklight,
    type RemoteSettings,
    type TouchSensitivity,
  } from './remote-config';
  import { RF_SLOT_COUNT, rfActionsLocked } from '../../../lib/services/rf-status';

  /**
   * The settings of the touchscreen remote in one slot (docs/UI_DESIGN.md 7.6 and 10.2, Settings
   * page): read from the Hub, saved with the Save bar, which stores them and pushes them over RF.
   */
  interface Props extends ScreenProps {
    http?: RfHttp;
    hub?: Pick<HubStore, 'rfStatus'>;
    snackbar?: Pick<SnackbarService, 'show'>;
  }

  let { params, http = appHubHttp, hub = getHub(), snackbar = appSnackbar() }: Props = $props();

  const slot = $derived(Number(params['slot']));
  const validSlot = $derived(Number.isInteger(slot) && slot >= 1 && slot <= RF_SLOT_COUNT);
  /** Read when the page opens before the Hub pushed a status (a reload on this URL). */
  let readStatus = $state<RfStatus | null>(null);
  const status = $derived(hub.rfStatus ?? readStatus);
  const remote = $derived(status?.slots.find((candidate) => candidate.slot === slot));
  /**
   * Why there is no form, from the status, before and after the settings are read: the Hub serves
   * a settings file to any slot but a Companion's, an empty one or a USB dongle's included
   * (rf_api.c), and answers with the stopped status while hub_rf does not run.
   */
  const unavailable = $derived.by(() => {
    if (!validSlot || (status && !remote?.active)) {
      return t('remote_settings.no_remote', { slot: params['slot'] ?? '' });
    }
    if (status && !status.running) return t('rf.service_stopped');
    if (remote?.has_screen === false) return t('remote_settings.no_settings');
    return null;
  });
  const ready = $derived(status !== null && unavailable === null);

  let config = $state<RfRemoteConfig | null>(null);
  let stored = $state<RemoteSettings | null>(null);
  let edited = $state<RemoteSettings | null>(null);
  /** The slot whose settings were asked for: an answer for another one is dropped. */
  let requested = 0;
  let loadFailed = $state(false);
  let saving = $state(false);
  /** The two questions before headless mode: 1, then 2. */
  let headlessStep = $state(0);
  type ChoiceName =
    | 'language'
    | 'timeout'
    | 'btnBacklight'
    | 'nightStart'
    | 'nightEnd'
    | 'theme'
    | 'layout'
    | 'fontSize'
    | 'touchSensitivity';
  let choosing = $state<ChoiceName | null>(null);

  const dirty = $derived(
    stored !== null && edited !== null && changedSettings(stored, edited).length > 0,
  );
  const locked = $derived(rfActionsLocked(status));
  guardUnsavedChanges(() => dirty, { holdsPush: true, saving: () => saving });

  function show(answer: RfRemoteConfig): void {
    config = answer;
    stored = readRemoteSettings(answer);
    edited = { ...stored };
  }

  async function load(): Promise<void> {
    const asked = (requested = slot);
    try {
      const answer = await getRemoteConfig(http, asked);
      if (asked === slot) show(answer);
    } catch {
      if (asked === slot) loadFailed = true;
    }
  }

  async function readStatusOnce(): Promise<void> {
    try {
      readStatus = await getRfStatus(http);
    } catch {
      loadFailed = true;
    }
  }

  function retry(): void {
    loadFailed = false;
    requested = 0;
    if (!status) void readStatusOnce();
  }

  // The shell keeps this page when only the slot changes: the next slot starts afresh.
  $effect(() => {
    void slot;
    untrack(() => {
      config = stored = edited = null;
      requested = headlessStep = 0;
      choosing = null;
      loadFailed = false;
    });
  });

  // The settings are read once the status says there is a remote with a screen to read them from.
  $effect(() => {
    if (ready && config === null && !loadFailed && requested !== slot) untrack(() => void load());
  });

  async function save(): Promise<void> {
    if (!ready || !config || !stored || !edited) return;
    saving = true;
    try {
      const body = remoteConfigBody(config, edited, slot);
      try {
        await saveRemoteConfig(http, slot, body);
      } catch (error) {
        showFailure(snackbar, t('remote_settings.save_failed', { error: errorMessage(error) }));
        return;
      }
      // Stored: the form is what the Hub has now, even when reading it back fails.
      config = body;
      stored = { ...edited };
      snackbar.show(t('remote_settings.saved'));
      // The Hub is the source of truth: show what it stored.
      await getRemoteConfig(http, slot).then(show, () => undefined);
    } finally {
      saving = false;
    }
  }

  function setHeadless(on: boolean): void {
    if (!on || !edited) return;
    // Off until both questions are answered.
    edited.noScreen = false;
    headlessStep = 1;
  }

  const BACKLIGHT: Record<ButtonBacklight, MessageKey> = {
    0: 'remote_settings.backlight_off',
    1: 'remote_settings.backlight_awake',
    2: 'remote_settings.backlight_night',
  };
  const SENSITIVITY: Record<TouchSensitivity, MessageKey> = {
    1: 'remote_settings.sensitivity_low',
    2: 'remote_settings.sensitivity_normal',
    3: 'remote_settings.sensitivity_high',
  };
  const HOURS = Array.from({ length: 24 }, (_, hour) => hour);

  const labelled = <T extends string | number>(
    values: readonly T[],
    label: (value: T) => string,
  ): RadioOption[] => values.map((value) => ({ value, label: label(value) }));
  const hour = (value: number) => `${String(value).padStart(2, '0')}:00`;

  const choices = $derived.by((): Record<ChoiceName, { title: string; options: RadioOption[] }> => {
    // A timeout another client stored stays one of the choices.
    const timeouts = [...new Set([...SCREEN_TIMEOUTS, edited?.timeout ?? 10])].sort(
      (a, b) => a - b,
    );
    const REMOTE_LANGUAGE_NAMES: Record<string, string> = { he: 'עברית' };
    const language = (code: string) =>
      LOCALES.find((locale) => locale.code === code)?.name ?? REMOTE_LANGUAGE_NAMES[code] ?? code;
    return {
      language: {
        title: t('remote_settings.language'),
        options: labelled(REMOTE_LANGUAGES, language),
      },
      timeout: {
        title: t('remote_settings.timeout'),
        options: labelled(timeouts, (count) => t('remote_settings.seconds', { count })),
      },
      btnBacklight: {
        title: t('remote_settings.backlight'),
        options: labelled([0, 1, 2] as const, (value) => t(BACKLIGHT[value])),
      },
      nightStart: { title: t('remote_settings.night_start'), options: labelled(HOURS, hour) },
      nightEnd: { title: t('remote_settings.night_end'), options: labelled(HOURS, hour) },
      theme: {
        title: t('remote_settings.theme'),
        options: labelled(REMOTE_THEMES, (theme) => t(`remote_settings.theme_${theme}`)),
      },
      layout: {
        title: t('remote_settings.layout'),
        options: labelled(HOME_LAYOUTS, (layout) => t(`remote_settings.layout_${layout}`)),
      },
      fontSize: {
        title: t('remote_settings.font_size'),
        options: labelled(FONT_SIZES, (size) => t(`remote_settings.font_${size}`)),
      },
      touchSensitivity: {
        title: t('remote_settings.sensitivity'),
        options: labelled([1, 2, 3] as const, (value) => t(SENSITIVITY[value])),
      },
    };
  });

  // The remote shows a list while its buttons navigate, and the Hub stores one (rf_api.c); the
  // chosen layout stays, for when they stop.
  const shown = (name: ChoiceName) =>
    name === 'layout' && edited?.physicalNavEnabled ? 'list' : edited?.[name];
  function choiceLabel(name: ChoiceName): string {
    const value = shown(name);
    if (name === 'theme' && value === '') return t('remote_settings.theme_on_remote');
    return choices[name].options.find((option) => option.value === value)?.label ?? '';
  }

  function choose(value: string | number): void {
    // The value is one of the options built above for this setting.
    if (edited && choosing) edited[choosing] = value as never;
    choosing = null;
  }

  onMount(() => {
    if (validSlot && !status) void readStatusOnce();
  });
</script>

{#snippet choice(name: ChoiceName, disabled = false, subtitle?: string)}
  <ListRow
    title={choices[name].title}
    value={choiceLabel(name)}
    {subtitle}
    {disabled}
    chevron
    onclick={() => (choosing = name)}
  />
{/snippet}

{#if unavailable}
  <EmptyState message={unavailable} />
{:else if loadFailed}
  <EmptyState message={t('remote_settings.load_failed')}>
    {#snippet action()}
      <Button onclick={retry}>{t('actions.retry')}</Button>
    {/snippet}
  </EmptyState>
{:else if edited}
  <p class="intro">
    {[remote?.model_name, t('rf.slot', { slot })].filter(Boolean).join(' · ')}
  </p>
  <!-- Off while saving: the save reads the stored file again, which would replace new edits. -->
  <fieldset disabled={saving}>
    <section class="group">
      <ListGroup label={t('screen.remote_buttons')}>
        <ListRow
          title={t('screen.remote_buttons')}
          href={`#/settings/remotes/${slot}/buttons`}
          chevron
        />
      </ListGroup>
    </section>
    <section class="group">
      <SectionLabel label={t('remote_settings.activities')} id="rs-activities" />
      <ListGroup labelledby="rs-activities">
        {@render choice('language')}
        <li>
          <SwitchRow
            label={t('remote_settings.confirm_activity')}
            description={t('remote_settings.confirm_activity_detail')}
            bind:checked={edited.confirmActivity}
          />
        </li>
        <li>
          <SwitchRow
            label={t('remote_settings.numpad')}
            description={t('remote_settings.numpad_detail')}
            bind:checked={edited.numpadEnabled}
          />
        </li>
        <li>
          <SwitchRow
            label={t('remote_settings.headless')}
            description={t('remote_settings.headless_detail')}
            bind:checked={edited.noScreen}
            onchange={setHeadless}
          />
        </li>
      </ListGroup>
    </section>

    <section class="group">
      <SectionLabel label={t('remote_settings.display')} id="rs-display" />
      <ListGroup labelledby="rs-display">
        <li class="field">
          <Stepper
            label={t('remote_settings.brightness')}
            decrementLabel={t('remote_settings.brightness_less')}
            incrementLabel={t('remote_settings.brightness_more')}
            min={1}
            max={5}
            bind:value={edited.brightness}
          />
        </li>
        {@render choice('timeout')}
        {@render choice('btnBacklight')}
        {@render choice('nightStart')}
        {@render choice('nightEnd')}
        {@render choice('theme')}
        {@render choice(
          'layout',
          edited.physicalNavEnabled,
          edited.physicalNavEnabled ? t('remote_settings.layout_locked') : undefined,
        )}
        {@render choice('fontSize')}
      </ListGroup>
    </section>

    <section class="group">
      <SectionLabel label={t('remote_settings.touch')} id="rs-touch" />
      <ListGroup labelledby="rs-touch">
        <li>
          <SwitchRow
            label={t('remote_settings.touchscreen')}
            description={t('remote_settings.touchscreen_detail')}
            bind:checked={edited.touchEnabled}
          />
        </li>
        <li>
          <SwitchRow
            label={t('remote_settings.cap_buttons')}
            description={t('remote_settings.cap_buttons_detail')}
            bind:checked={edited.capButtonsEnabled}
          />
        </li>
        {@render choice('touchSensitivity')}
        <li>
          <SwitchRow
            label={t('remote_settings.physical_nav')}
            description={t('remote_settings.physical_nav_detail')}
            bind:checked={edited.physicalNavEnabled}
          />
        </li>
      </ListGroup>
    </section>

    <section class="group">
      <SectionLabel label={t('remotes.input_settings')} id="rs-keys" />

      <ListGroup labelledby="rs-keys">
        <li>
          <SwitchRow
            label={t('remotes.key_ack_label')}
            description={t('remotes.key_ack_desc')}
            bind:checked={edited.keyAckEnabled}
          />
        </li>

        <li class="field">
          <Stepper
            label={t('remotes.long_press_ms')}
            decrementLabel={t('remote_settings.long_press_shorter')}
            incrementLabel={t('remote_settings.long_press_longer')}
            min={LONG_PRESS_MS.min}
            max={LONG_PRESS_MS.max}
            step={50}
            bind:value={edited.longPressMs}
          />
        </li>

        <li class="field">
          <Stepper
            label={t('remotes.double_press_ms')}
            decrementLabel={t('remote_settings.double_press_shorter')}
            incrementLabel={t('remote_settings.double_press_longer')}
            min={DOUBLE_PRESS_MS.min}
            max={DOUBLE_PRESS_MS.max}
            step={10}
            bind:value={edited.doublePressMs}
          />
        </li>
      </ListGroup>
    </section>

    <section class="group">
      <SectionLabel label={t('remote_settings.power')} id="rs-power" />
      <ListGroup labelledby="rs-power">
        <li>
          <SwitchRow
            label={t('remote_settings.gyro')}
            description={t('remote_settings.gyro_detail')}
            bind:checked={edited.gyroEnabled}
          />
        </li>
      </ListGroup>
    </section>

    <section class="group">
      <SectionLabel label={t('remote_settings.system')} id="rs-system" />
      <ListGroup labelledby="rs-system">
        <li>
          <SwitchRow
            label={t('remote_settings.debug')}
            description={t('remote_settings.debug_detail')}
            bind:checked={edited.debugLogging}
          />
        </li>
      </ListGroup>
    </section>
  </fieldset>

  <div class="save-bar" {@attach keepSnackbarAbove()}>
    {#if locked}
      <p>{t('rf.locked', { slot: status?.ota?.slot ?? '' })}</p>
    {/if}
    <Button disabled={!dirty || locked} loading={saving} onclick={() => void save()}>
      {t('remote_settings.save')}
    </Button>
  </div>
{/if}

{#if choosing}
  <Sheet
    open
    title={choices[choosing].title}
    closeLabel={t('actions.close')}
    onclose={() => (choosing = null)}
  >
    <RadioGroup
      label={choices[choosing].title}
      options={choices[choosing].options}
      value={edited?.[choosing]}
      onchange={choose}
    />
  </Sheet>
{/if}

<Dialog
  open={headlessStep === 1}
  destructive
  title={t('remote_settings.headless_title')}
  message={t('remote_settings.headless_message')}
  confirmLabel={t('remote_settings.headless_continue')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => (headlessStep = 2)}
  oncancel={() => (headlessStep = 0)}
/>
<Dialog
  open={headlessStep === 2}
  destructive
  title={t('remote_settings.headless_confirm_title')}
  message={t('remote_settings.headless_confirm_message')}
  confirmLabel={t('remote_settings.headless_confirm')}
  cancelLabel={t('actions.cancel')}
  onconfirm={() => {
    headlessStep = 0;
    if (edited) edited.noScreen = true;
  }}
  oncancel={() => (headlessStep = 0)}
/>

<style>
  .intro {
    margin: 0 0 var(--space-2);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  fieldset {
    min-inline-size: 0;
    margin: 0;
    padding: 0;
    border: 0;
  }

  .group + .group {
    margin-top: var(--space-5);
  }

  /* A control in a list group, with the hairline a list row has above it. */
  li {
    list-style: none;
  }

  li:not(:first-child) {
    border-top: 1px solid var(--divider);
  }

  .field {
    padding: var(--space-2) var(--space-4);
  }

  /* The Save bar of docs/UI_DESIGN.md 10.2, kept in view at the bottom of the page. */
  .save-bar {
    position: sticky;
    /* Above the shell's bottom bar, which a medium window keeps on a sub-page. */
    bottom: var(--shell-bottom-inset, 0px);
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: flex-end;
    gap: var(--space-3);
    margin-top: var(--space-5);
    padding: var(--space-3) 0;
    background: var(--canvas);
  }

  .save-bar p {
    flex: 1;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }
</style>
