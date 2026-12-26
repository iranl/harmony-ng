<script lang="ts">
  import { untrack } from 'svelte';
  import Button from '../../../lib/components/Button.svelte';
  import FormSheet from '../../../lib/components/FormSheet.svelte';
  import IconPicker, { type IconPickerHttp } from '../../../lib/components/IconPicker.svelte';
  import SelectField from '../../../lib/components/SelectField.svelte';
  import SwitchRow from '../../../lib/components/SwitchRow.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import { choiceOf, pickedFields } from '../../devices/command-choice';
  import CommandField from '../../devices/CommandField.svelte';
  import HaValueField from '../../devices/HaValueField.svelte';
  import { haValueSpec, heldWith } from '../../devices/ha-value';
  import { storedIconName } from '../../../lib/icons/icon-name.svelte';
  import { deviceIconPaths } from '../../../lib/icons/item-icons';
  import {
    commandsOf,
    deviceById,
    keptValue,
    SLEEP_TIMER_MAX_MINUTES,
    summarizeBinding,
    type Names,
  } from './button-map';
  import { commandTitle } from '../../devices/devices';
  import { effectiveHoldBehavior } from '../../devices/hold-behavior';
  import {
    MAX_LABEL_LENGTH,
    screenButtonForm,
    screenButtonFromForm,
    type ScreenButton,
    type ScreenButtonsAt,
  } from './screen-buttons';

  /**
   * One on-screen button or favourite (docs/UI_INVENTORY.md 11.3.14, 11.3.21): its label, what it
   * sends and how the remote draws it. A device page's buttons send that device's commands, at
   * full width; a favourite, a third of the width.
   */
  interface Props {
    /** The button as stored; `{}` for a new one. */
    button: ScreenButton;
    isNew: boolean;
    at: ScreenButtonsAt;
    /** The activities and devices an action is named by. */
    names: Names;
    /** The device a new button of an activity starts on. */
    deviceId: string;
    /** Set when the list changed under the sheet: the edit cannot be placed. */
    error: string | null;
    onsave: (button: ScreenButton) => void;
    onclose: () => void;
    /** Optional callback to jump straight into the Long/Double press editor for this button. */
    onmultipress?: () => void;
    /** Where the icon picker reads the Hub's icons; the app's client by default. */
    iconHttp?: IconPickerHttp;
    /** Whether the selected remote reports device_icons support (false shows an update note). */
    remoteDeviceIcons?: boolean;
  }

  let {
    button,
    isNew,
    at,
    names,
    deviceId,
    error,
    onsave,
    onclose,
    onmultipress,
    iconHttp,
    remoteDeviceIcons = true,
  }: Props = $props();

  const devices = $derived(names.devices);

  // The list mounts the sheet for one button: it starts from that button.
  let form = $state(
    untrack(() =>
      screenButtonForm(button, devices, at.scope === 'device' ? at.deviceId : deviceId),
    ),
  );
  let missing = $state(false);
  let choosingIcon = $state(false);

  /**
   * Enter in the picker's search, address or name fields stays there: the sheet is a form, and
   * Enter would save the button with the picker still open.
   */
  function keepEnter(node: HTMLElement) {
    const keep = (event: KeyboardEvent) => {
      const field = event.target;
      if (event.key !== 'Enter' || !(field instanceof HTMLInputElement)) return;
      if (['text', 'search', 'url'].includes(field.type)) event.preventDefault();
    };
    node.addEventListener('keydown', keep);
    return () => node.removeEventListener('keydown', keep);
  }

  /** An activity's buttons and favourites pick their device; a device page's are its own. */
  const onActivity = $derived(at.scope !== 'device');
  /** A favourite is always a third of the width (docs/API.md 7.6). */
  const favourite = $derived(at.scope === 'favorites');
  // An action the sheet does not offer (an activity, a layer...) is kept unless replaced.
  const kept = untrack(() => form.action === 'kept');
  const actions = $derived([
    ...(kept
      ? [
          {
            value: 'kept',
            label: t('screen_buttons.action_kept', { action: summarizeBinding(button, names) }),
          },
        ]
      : []),
    { value: 'command', label: t('remotes.action_command') },
    ...(onActivity ? [{ value: 'sleep_timer', label: t('remotes.action_sleep_timer') }] : []),
  ]);
  const commands = $derived(commandsOf(deviceById(devices, form.deviceId)));
  const selectedDevice = $derived(deviceById(devices, form.deviceId));
  const selectedCommand = $derived(
    form.action === 'command' && form.commandIndex !== ''
      ? (commands[Number(form.commandIndex)] ?? null)
      : null,
  );
  const placeholder = $derived(
    form.action === 'sleep_timer'
      ? t('remotes.action_sleep_timer')
      : form.action === 'kept'
        ? ''
        : selectedDevice && selectedCommand
          ? commandTitle(selectedDevice, selectedCommand, devices)
          : '',
  );

  /** What value the picked command takes (docs/API.md 12.4): none for most commands. */
  const valueSpec = $derived(
    haValueSpec(
      deviceById(devices, form.deviceId),
      form.commandIndex === '' ? null : commands[Number(form.commandIndex)],
      devices,
    ),
  );
  const holdInfo = $derived(
    heldWith(effectiveHoldBehavior(selectedDevice, selectedCommand), valueSpec, form.value),
  );

  function submit(): void {
    const built = screenButtonFromForm(
      form,
      button,
      devices,
      t('remotes.action_sleep_timer'),
      at.scope === 'device' ? at.deviceId : undefined,
      Boolean(selectedCommand?.icon),
    );
    missing = built === null;
    if (built) onsave(built);
  }
</script>

<FormSheet
  open
  title={t(isNew ? 'screen_buttons.new_title' : 'screen_buttons.edit_title')}
  closeLabel={t('actions.close')}
  submitLabel={t('actions.save')}
  error={missing ? t('screen_buttons.no_command') : error}
  onsubmit={submit}
  {onclose}
>
  <TextField
    label={t('screen_buttons.label')}
    hint={t(onActivity ? 'screen_buttons.label_hint' : 'screen_buttons.label_hint_device')}
    maxlength={MAX_LABEL_LENGTH}
    {placeholder}
    bind:value={form.label}
  />
  {#if actions.length > 1}
    <SelectField label={t('remotes.action_type')} bind:value={form.action} options={actions} />
  {/if}
  {#if form.action === 'sleep_timer'}
    <TextField
      type="number"
      label={t('remotes.sleep_minutes')}
      min={0}
      max={SLEEP_TIMER_MAX_MINUTES}
      bind:value={form.sleepMinutes}
    />
  {:else if form.action === 'command'}
    <CommandField
      devices={onActivity ? devices : devices.filter(({ id }) => String(id) === form.deviceId)}
      inventory={devices}
      current={choiceOf(form)}
      onpick={(match) => Object.assign(form, pickedFields(match))}
    />
    <HaValueField
      spec={valueSpec}
      stored={keptValue(
        // A device page's button that names no device is the page's.
        at.scope === 'device' && !button.targetDevice
          ? { deviceId: at.deviceId, ...button }
          : button,
        form.deviceId,
        selectedCommand?.name ?? '',
      )}
      bind:value={form.value}
    />
  {/if}
  <div class="icon">
    <span>
      {t('screen_buttons.icon_name', {
        icon: form.icon ? storedIconName(form.icon) : t('screen_buttons.icon_none'),
      })}
    </span>
    <Button variant="text" size="small" onclick={() => (choosingIcon = !choosingIcon)}>
      {t(choosingIcon ? 'screen_buttons.icon_hide' : 'screen_buttons.icon_choose')}
    </Button>
    {#if form.icon}
      <Button variant="text" size="small" onclick={() => (form.icon = '')}>
        {t('screen_buttons.icon_remove')}
      </Button>
    {/if}
  </div>
  {#if choosingIcon}
    <!-- Any stock or uploaded icon: the Hub sends each to the remote with the buttons. -->
    <div {@attach keepEnter}>
      <IconPicker
        label={t('screen_buttons.icon')}
        choices={[]}
        choicesCategory="commands"
        value={form.icon}
        draw={(icon) => deviceIconPaths({ icon, name: '' })}
        onchange={(icon) => {
          form.icon = icon;
          choosingIcon = false;
        }}
        http={iconHttp}
      />
    </div>
  {/if}
  {#if !form.icon && selectedCommand?.icon}
    <p class="note">
      {t('screen_buttons.uses_command_icon', { icon: storedIconName(selectedCommand.icon) })}
    </p>
  {/if}
  {#if !onActivity && !remoteDeviceIcons}
    <p class="note">{t('screen_buttons.device_icons_update_remote')}</p>
  {/if}
  {#if onActivity && !favourite}
    <SelectField
      label={t('screen_buttons.width')}
      bind:value={form.width}
      options={[
        { value: '100', label: t('screen_buttons.width_full') },
        { value: '50', label: t('screen_buttons.width_half') },
        { value: '33', label: t('screen_buttons.width_third') },
      ]}
    />
  {/if}
  <!-- The remote leaves the label out only for a button that has an icon to show. -->
  {#if form.icon || selectedCommand?.icon}
    <SwitchRow label={t('screen_buttons.icon_only')} bind:checked={form.iconOnly} />
  {/if}
  <SwitchRow label={t('remotes.confirm_press')} bind:checked={form.confirm} />
  {#if form.action === 'command' && selectedCommand && holdInfo}
    <div class="hold-summary">
      <div class="hold-summary-text">
        <strong>{t('hold_ui.section_title')}</strong>
        <span>
          {t(
            holdInfo.mode === 'auto'
              ? holdInfo.repeats
                ? 'hold_ui.auto_repeats'
                : 'hold_ui.auto_once'
              : holdInfo.repeats
                ? 'hold_ui.explicit_repeats'
                : 'hold_ui.explicit_once',
          )}
        </span>
      </div>
      {#if !isNew && onmultipress}
        <Button variant="outlined" size="small" onclick={onmultipress}>
          {t('screen_buttons.multi_press')}
        </Button>
      {/if}
    </div>
  {/if}
</FormSheet>

<style>
  .hold-summary {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    padding: var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-key);
    background: var(--card);
  }

  .hold-summary-text {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    font-size: var(--size-caption);
    color: var(--text-variant);
  }

  .hold-summary-text strong {
    color: var(--text);
    font-size: var(--size-subtitle);
  }

  .icon {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
</style>
