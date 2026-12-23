<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { IR_PORTS_ALL, IR_PORT_REMOTE, irPortLabels } from './settings/device-form';

  /**
   * The IR outputs a device or a command sends on (docs/API.md 3.1: a mask, bit 0 the Hub's own
   * emitters, bits 1 and 2 jacks 1 and 2, on a Hub Pro 2400 bits 3 to 6 jacks 3 to 6). A Hub with
   * three outputs keeps the list of every combination; a Pro, whose 7 outputs make 127 of them,
   * gets one chip per output (issue #827). `0` is the device's own port for a command
   * (`useDevice` names it) and no output for a device. Bit 7 (`IR_PORT_REMOTE`) is the screen
   * remote's own emitter ("RF remote", docs/API.md 5.2b), on or off beside the Hub's outputs.
   */
  interface Props {
    label: string;
    hint?: string;
    /** The Hub's IR outputs (`ir_outputs`, 3 or 7). */
    outputs: number;
    value: number;
    /** The list's values and labels on a three-output Hub. */
    options: { value: string; label: string }[];
    /** A command: the switch that sends it on the device's port (`0`). */
    useDevice?: string;
    /** A paired remote sends IR itself: the "RF remote" switch shows (it also shows when set). */
    remote?: boolean;
    /** A command: the device's outputs, which `0` sends on. The "RF remote" switch starts from
     *  them, so a command on the device's port can add the remote's emitter. */
    devicePort?: number;
    onchange: (value: number) => void;
  }

  let {
    label,
    hint,
    outputs,
    value,
    options,
    useDevice,
    remote = false,
    devicePort = 0,
    onchange,
  }: Props = $props();

  const uid = $props.id();
  const labels = $derived(irPortLabels(outputs));
  const all = $derived(outputs >= 7 ? IR_PORTS_ALL : 7);

  /** The Hub's outputs of the value, without the remote's bit. */
  const hubValue = $derived(value & ~IR_PORT_REMOTE);
  /** What the value sends on: a command's `0` is the device's outputs. */
  const effective = $derived(useDevice && value === 0 ? devicePort : value);
  const remoteOn = $derived((effective & IR_PORT_REMOTE) !== 0);
  const showRemote = $derived(remote || remoteOn);

  /** A command's list value for the remote's emitter alone: `0` there is the device's port, so
   *  "none of the Hub's outputs" needs its own entry, offered while the remote is on. */
  const REMOTE_ONLY = 'remote-only';
  const selectOptions = $derived(
    useDevice && remoteOn
      ? [...options, { value: REMOTE_ONLY, label: t('device_settings.port_0') }]
      : options,
  );

  /** The Hub's outputs changed: the remote's bit stays as it is. */
  function emit(hub: number): void {
    onchange(hub | (remoteOn ? IR_PORT_REMOTE : 0));
  }

  /** A command's last chip stays on: no output is the switch above (the device's port), not a
   *  chip. With the remote on, the Hub's outputs can all go off. */
  function lastOne(bit: number): boolean {
    return !!useDevice && !remoteOn && (hubValue & all) === 1 << bit;
  }

  function toggle(bit: number, on: boolean): void {
    const current = value === 0 ? 0 : hubValue & all;
    emit(on ? current | (1 << bit) : current & ~(1 << bit));
  }

  /** The remote's bit on or off. A command on the device's port gets the device's outputs with
   *  the bit changed, or `0` again when that is the device's own setting. */
  function setRemote(on: boolean): void {
    const base = effective & ~IR_PORT_REMOTE;
    const next = on ? base | IR_PORT_REMOTE : base;
    onchange(useDevice && (next === devicePort || next === 0) ? 0 : next);
  }
</script>

{#if outputs < 7}
  <SelectField
    {label}
    {hint}
    options={selectOptions}
    value={useDevice && value === IR_PORT_REMOTE
      ? REMOTE_ONLY
      : String(hubValue > 7 ? hubValue & 7 || 7 : hubValue)}
    onchange={(next) =>
      next === REMOTE_ONLY
        ? onchange(IR_PORT_REMOTE)
        : useDevice && Number(next) === 0
          ? onchange(0)
          : emit(Number(next))}
  />
  {#if showRemote}
    <SwitchRow
      label={t('device_settings.output_remote')}
      description={t('device_settings.output_remote_hint')}
      checked={remoteOn}
      onchange={setRemote}
    />
  {/if}
{:else}
  <div class="ports" role="group" aria-labelledby="{uid}-label">
    <div class="head">
      <span id="{uid}-label" class="label">{label}</span>
      <div class="quick">
        <Button
          variant="text"
          size="small"
          disabled={(hubValue & all) === all}
          onclick={() => emit(all)}
        >
          {t('device_settings.port_all')}
        </Button>
        {#if !useDevice}
          <Button variant="text" size="small" disabled={value === 0} onclick={() => onchange(0)}>
            {t('device_settings.port_0')}
          </Button>
        {/if}
      </div>
    </div>
    {#if useDevice}
      <SwitchRow
        label={useDevice}
        checked={value === 0}
        onchange={(on) => onchange(on ? 0 : all)}
      />
    {/if}
    {#if !useDevice || value !== 0}
      <div class="chips">
        {#each labels as name, bit (bit)}
          <Chip
            variant="filter"
            label={name}
            selected={value !== 0 && (hubValue & (1 << bit)) !== 0}
            disabled={lastOne(bit)}
            onchange={(on) => toggle(bit, on)}
          />
        {/each}
      </div>
    {/if}
    {#if showRemote}
      <SwitchRow
        label={t('device_settings.output_remote')}
        description={t('device_settings.output_remote_hint')}
        checked={remoteOn}
        onchange={setRemote}
      />
    {/if}
    {#if hint}
      <p class="hint">{hint}</p>
    {:else if !useDevice && value === 0}
      <p class="hint">{t('device_settings.port_0')}</p>
    {/if}
  </div>
{/if}

<style>
  .ports {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
  }

  .quick {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }

  .label {
    font-size: var(--size-label);
    color: var(--text-variant);
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .hint {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-label);
  }
</style>
