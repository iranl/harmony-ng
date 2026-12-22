<script lang="ts">
  import Chip from '../../../lib/components/Chip.svelte';
  import TextField from '../../../lib/components/TextField.svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import { REMOTE_COMMANDS_MAX } from '../devices';
  import { climateLabel, type ClimateChoice } from './climate';

  /**
   * The air conditioner picker of a SmartIR climate file (UI_INVENTORY 7.4.12, legacy
   * `#irdbAcPicker`): the modes, fan speeds, swing and temperature range to import. Each change
   * gives a new choice, which ticks the codes that match.
   */
  interface Props {
    /** What the file's states offer. */
    options: ClimateChoice;
    choice: ClimateChoice;
    /** The file has more codes than a remote takes: the user picks the modes first. */
    crowded: boolean;
    onchange: (choice: ClimateChoice) => void;
  }

  let { options, choice, crowded, onchange }: Props = $props();

  type ListKey = 'modes' | 'fans' | 'swings';
  const GROUPS: readonly { key: ListKey; label: MessageKey }[] = [
    { key: 'modes', label: 'command_add.community_ac_modes' },
    { key: 'fans', label: 'command_add.community_ac_fans' },
    { key: 'swings', label: 'command_add.community_ac_swing' },
  ];

  function toggle(key: ListKey, value: string, on: boolean): void {
    // In the file's order, whatever order they are ticked in.
    const next = options[key].filter((each) => (each === value ? on : choice[key].includes(each)));
    onchange({ ...choice, [key]: next });
  }

  /**
   * A bound of the range, once a number is typed. An emptied field goes back to the file's own
   * bound, as the legacy picker does, and shows it again (also when the choice had it already).
   */
  function bound(key: 'min' | 'max', field: HTMLInputElement): void {
    const value = Number(field.value);
    if (field.value.trim() !== '' && Number.isFinite(value)) {
      onchange({ ...choice, [key]: value });
      return;
    }
    field.value = String(options[key]);
    onchange({ ...choice, [key]: options[key] });
  }
</script>

<section class="picker" aria-labelledby="climate-title">
  <h3 id="climate-title">{t('command_add.community_ac_title')}</h3>
  <p class="note">
    {crowded
      ? t('command_add.community_ac_first', { max: REMOTE_COMMANDS_MAX })
      : t('command_add.community_ac_help')}
  </p>
  {#each GROUPS as group (group.key)}
    {#if options[group.key].length > 0}
      <div class="chips" role="group" aria-label={t(group.label)}>
        <span class="label" aria-hidden="true">{t(group.label)}</span>
        {#each options[group.key] as value (value)}
          <Chip
            variant="filter"
            label={climateLabel(value)}
            selected={choice[group.key].includes(value)}
            onchange={(on) => toggle(group.key, value, on)}
          />
        {/each}
      </div>
    {/if}
  {/each}
  {#if options.min !== null && options.max !== null}
    <div class="range">
      <TextField
        label={t('command_add.community_ac_min')}
        type="number"
        step="0.5"
        min={options.min}
        max={options.max}
        value={String(choice.min ?? options.min)}
        onchange={(event) => bound('min', event.currentTarget)}
      />
      <TextField
        label={t('command_add.community_ac_max')}
        type="number"
        step="0.5"
        min={options.min}
        max={options.max}
        value={String(choice.max ?? options.max)}
        onchange={(event) => bound('max', event.currentTarget)}
      />
    </div>
  {/if}
</section>

<style>
  .picker {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  h3 {
    margin: 0;
    font-size: var(--size-title, 1rem);
  }

  .note,
  .label {
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
  }

  .chips {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }

  .label {
    flex: 0 0 100%;
  }

  .range {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .range > :global(*) {
    flex: 1 1 8rem;
  }
</style>
