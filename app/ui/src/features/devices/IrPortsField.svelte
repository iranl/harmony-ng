<script lang="ts">
  import Button from '../../lib/components/Button.svelte';
  import Chip from '../../lib/components/Chip.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import SwitchRow from '../../lib/components/SwitchRow.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { IR_PORTS_ALL, irPortLabels } from './settings/device-form';

  /**
   * The IR outputs a device or a command sends on (docs/API.md 3.1: a mask, bit 0 the Hub's own
   * emitters, bits 1 and 2 jacks 1 and 2, on a Hub Pro 2400 bits 3 to 6 jacks 3 to 6). A Hub with
   * three outputs keeps the list of every combination; a Pro, whose 7 outputs make 127 of them,
   * gets one chip per output (issue #827). `0` is the device's own port for a command
   * (`useDevice` names it) and no output for a device.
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
    onchange: (value: number) => void;
  }

  let { label, hint, outputs, value, options, useDevice, onchange }: Props = $props();

  const uid = $props.id();
  const labels = $derived(irPortLabels(outputs));
  const all = $derived(outputs >= 7 ? IR_PORTS_ALL : 7);

  /** A command's last chip stays on: no output is the switch above (the device's port), not a chip. */
  function lastOne(bit: number): boolean {
    return !!useDevice && (value & all) === 1 << bit;
  }

  function toggle(bit: number, on: boolean): void {
    const current = value === 0 ? 0 : value & all;
    onchange(on ? current | (1 << bit) : current & ~(1 << bit));
  }
</script>

{#if outputs < 7}
  <SelectField
    {label}
    {hint}
    {options}
    value={String(value > 7 ? value & 7 || 7 : value)}
    onchange={(next) => onchange(Number(next))}
  />
{:else}
  <div class="ports" role="group" aria-labelledby="{uid}-label">
    <div class="head">
      <span id="{uid}-label" class="label">{label}</span>
      <div class="quick">
        <Button
          variant="text"
          size="small"
          disabled={(value & all) === all}
          onclick={() => onchange(all)}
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
            selected={value !== 0 && (value & (1 << bit)) !== 0}
            disabled={lastOne(bit)}
            onchange={(on) => toggle(bit, on)}
          />
        {/each}
      </div>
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
