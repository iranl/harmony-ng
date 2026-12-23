<script lang="ts">
  import caret from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import Badge from '../../lib/components/Badge.svelte';
  import Icon from '../../lib/components/Icon.svelte';
  import Sheet from '../../lib/components/Sheet.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { Device } from '../../lib/services/types';
  import { choiceBadge, isChosen, type CommandChoice } from './command-choice';
  import CommandPicker from './CommandPicker.svelte';
  import { commandTitle, deviceCommands, type CommandMatch } from './devices';

  /**
   * The device and command a form sends, in one field: a press opens the {@link CommandPicker} in
   * a sheet, which closes on a pick. `onpick` and `onnone` are called for a change only.
   */
  interface Props {
    label?: string;
    /** The devices to pick from, in order; a single one is not named in the field. */
    devices: readonly Device[];
    /** Every device of the Hub, for the names of Home Assistant commands on Combined devices. */
    inventory?: readonly Device[];
    /** An empty `deviceId` is "do nothing" when `onnone` offers it. */
    current: CommandChoice;
    hint?: string;
    onpick: (match: CommandMatch) => void;
    onnone?: () => void;
  }

  let {
    label = t('remotes.target_command'),
    devices,
    inventory = devices,
    current,
    hint,
    onpick,
    onnone,
  }: Props = $props();

  const uid = $props.id();
  const caretPaths = phosphorPaths(caret);
  let open = $state(false);

  const chosen = $derived(
    devices.flatMap(deviceCommands).find((match) => isChosen(match, current)),
  );
  const badge = $derived(chosen && choiceBadge(chosen));
  const text = $derived.by(() => {
    if (chosen) {
      const title = commandTitle(chosen.device, chosen.command, inventory);
      return devices.length > 1 ? `${chosen.device.name} › ${title}` : title;
    }
    return onnone && current.deviceId === ''
      ? t('remotes.action_none')
      : t('device_inputs.command_choose');
  });
</script>

<div class="field">
  <span class="label" id={`${uid}-label`}>{label}</span>
  <button
    type="button"
    class="value"
    aria-haspopup="dialog"
    aria-labelledby={`${uid}-label ${uid}-value`}
    aria-describedby={hint ? `${uid}-hint` : undefined}
    onclick={() => (open = true)}
  >
    <span class="text" id={`${uid}-value`}>
      {text}
      {#if badge}<Badge label={badge} />{/if}
    </span>
    <span class="caret"><Icon paths={caretPaths} size={20} /></span>
  </button>
  {#if hint}<p id={`${uid}-hint`} class="hint">{hint}</p>{/if}
</div>

<Sheet
  {open}
  title={t('device_inputs.command_choose')}
  closeLabel={t('actions.close')}
  onclose={() => (open = false)}
>
  <CommandPicker
    {devices}
    {inventory}
    {current}
    autofocus
    onpick={(match) => {
      open = false;
      if (!isChosen(match, current)) onpick(match);
    }}
    onnone={onnone &&
      (() => {
        open = false;
        if (current.deviceId !== '') onnone();
      })}
  />
</Sheet>

<style>
  .field {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    min-width: 0;
  }

  .label {
    font-size: var(--size-label);
    font-weight: 500;
    line-height: 1.3;
  }

  .value {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: var(--touch-min);
    padding: var(--space-2) var(--space-3);
    border: 1px solid var(--outline);
    border-radius: var(--radius-chip);
    background: var(--key);
    color: var(--text);
    font: inherit;
    font-size: var(--size-row);
    line-height: 1.3;
    text-align: start;
    cursor: pointer;
  }

  .text {
    flex: 1;
    min-width: 0;
  }

  .caret {
    display: inline-flex;
    color: var(--text-variant);
  }

  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    line-height: 1.4;
  }
</style>
