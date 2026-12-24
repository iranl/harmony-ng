<script lang="ts">
  import Dialog from '../../../lib/components/Dialog.svelte';
  import ListGroup from '../../../lib/components/ListGroup.svelte';
  import ListRow from '../../../lib/components/ListRow.svelte';
  import RadioGroup, { type RadioOption } from '../../../lib/components/RadioGroup.svelte';
  import SectionLabel from '../../../lib/components/SectionLabel.svelte';
  import Sheet from '../../../lib/components/Sheet.svelte';
  import Stepper from '../../../lib/components/Stepper.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import { LOCALES, t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import type { SnackbarService } from '../../../lib/components/snackbar.svelte.js';
  import type { HubHttpClient } from '../../../lib/services/http';
  import type { Device, RfSlot } from '../../../lib/services/types';
  import {
    FONT_SIZES,
    HOME_LAYOUTS,
    REMOTE_LANGUAGES,
    REMOTE_THEMES,
    SCREEN_TIMEOUTS,
    type ButtonBacklight,
    type RemoteSettings,
    type TouchSensitivity,
  } from './remote-config';
  import HaIconsSection from './HaIconsSection.svelte';
  import HoldBehaviorCard from './HoldBehaviorCard.svelte';

  /**
   * The settings of a touchscreen remote (docs/UI_DESIGN.md 7.6), a section of the remotes' page,
   * which reads them, compares them with the Hub's and saves them.
   */
  interface Props {
    remote: RfSlot;
    edited: RemoteSettings;
    /** The button map has navigation keys: the home layout is a list. */
    navLocked: boolean;
    /** Off while saving: the save reads the stored file again, which would replace new edits. */
    disabled: boolean;
    /** The Home Assistant icons, which every remote shares: read and saved on their own. */
    devices: readonly Device[];
    http: Pick<HubHttpClient, 'get' | 'post' | 'baseUrl'>;
    snackbar: Pick<SnackbarService, 'show'>;
  }

  let {
    remote,
    edited = $bindable(),
    navLocked,
    disabled,
    devices,
    http,
    snackbar,
  }: Props = $props();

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

  function setHeadless(on: boolean): void {
    if (!on) return;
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

  const packageHint = $derived<MessageKey>(
    (remote.theme_api ?? 0) > 0
      ? 'remote_settings.theme_package'
      : 'remote_settings.theme_package_old',
  );
  const choices = $derived.by((): Record<ChoiceName, { title: string; options: RadioOption[] }> => {
    // A timeout another client stored stays one of the choices.
    const timeouts = [...new Set([...SCREEN_TIMEOUTS, edited.timeout])].sort((a, b) => a - b);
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
        // Dark and Light come from the remote plugin catalog: a remote without them keeps its theme.
        // One that takes no packages (theme_api 0) has them only from an older update
        options: labelled(REMOTE_THEMES, (theme) => t(`remote_settings.theme_${theme}`)).map(
          (option) =>
            option.value === 'dark' || option.value === 'light'
              ? { ...option, description: t(packageHint) }
              : option,
        ),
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

  // The remote shows a list while the button map has navigation keys, and the Hub sends and stores
  // `list` then (rf_api.c): the layout chosen before is not kept, pick it again when they go.
  const shown = (name: ChoiceName) => (name === 'layout' && navLocked ? 'list' : edited[name]);
  function choiceLabel(name: ChoiceName): string {
    const value = shown(name);
    if (name === 'theme' && value === '') return t('remote_settings.theme_on_remote');
    return choices[name].options.find((option) => option.value === value)?.label ?? '';
  }

  function choose(value: string | number): void {
    // The value is one of the options built above for this setting.
    if (choosing) edited[choosing] = value as never;
    choosing = null;
  }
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

<fieldset {disabled}>
  {#if (remote.theme_api ?? 0) > 0}
    <section class="group">
      <ListGroup label={t('remote_plugins.title')}>
        <ListRow
          title={t('remote_plugins.title')}
          subtitle={t('remote_plugins.row_detail')}
          href={`#/settings/remotes/${remote.slot}/plugins`}
          chevron
        />
      </ListGroup>
    </section>
  {/if}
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
        navLocked,
        navLocked ? t('remote_settings.layout_locked') : undefined,
      )}
      {@render choice('fontSize')}
    </ListGroup>
  </section>

  <HaIconsSection {devices} {http} {snackbar} />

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
        <HoldBehaviorCard
          bind:longPressMs={edited.longPressMs}
          bind:doublePressMs={edited.doublePressMs}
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
      value={edited[choosing]}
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
    edited.noScreen = true;
  }}
  oncancel={() => (headlessStep = 0)}
/>

<style>
  fieldset {
    min-inline-size: 0;
    margin: 0;
    padding: 0;
    border: 0;
  }

  /* HaIconsSection is a component of its own: its section is out of this style's scope. */
  .group + .group,
  .group + :global(.ha-icons),
  :global(.ha-icons) + .group {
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
</style>
