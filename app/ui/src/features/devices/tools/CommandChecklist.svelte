<script lang="ts">
  import Button from '../../../lib/components/Button.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { DeviceCommand } from '../../../lib/services/types';

  /** The commands of the IR lab's run, ticked in a list, with Select all and Clear. */
  interface Props {
    label: string;
    commands: readonly DeviceCommand[];
    /** The positions of the ticked commands in `commands`. */
    chosen: ReadonlySet<number>;
    disabled?: boolean;
    onchange: (chosen: ReadonlySet<number>) => void;
  }

  let { label, commands, chosen, disabled = false, onchange }: Props = $props();

  const labelId = $props.id();

  function toggle(index: number, checked: boolean): void {
    const others = [...chosen].filter((other) => other !== index);
    onchange(new Set(checked ? [...others, index] : others));
  }
</script>

<fieldset class="checklist" aria-labelledby={labelId} {disabled}>
  <div class="head">
    <span id={labelId} class="label">{label}</span>
    <Button
      size="small"
      variant="text"
      onclick={() => onchange(new Set(commands.keys()))}
      disabled={disabled || chosen.size === commands.length}
    >
      {t('ir_tools.select_all')}
    </Button>
    <Button
      size="small"
      variant="text"
      onclick={() => onchange(new Set())}
      disabled={disabled || chosen.size === 0}
    >
      {t('ir_tools.clear')}
    </Button>
  </div>
  <ul>
    {#each commands as command, index (index)}
      <li>
        <label>
          <input
            type="checkbox"
            checked={chosen.has(index)}
            onchange={(event) => toggle(index, event.currentTarget.checked)}
          />
          <span>{command.name}</span>
        </label>
      </li>
    {/each}
  </ul>
</fieldset>

<style>
  .checklist {
    margin: 0;
    padding: 0;
    border: 0;
    min-width: 0;
  }

  .head {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    margin-bottom: var(--space-2);
  }

  .label {
    flex: 1;
    color: var(--text);
    font-size: var(--size-label);
    font-weight: 600;
  }

  ul {
    max-height: 22rem;
    margin: 0;
    padding: var(--space-1) 0;
    overflow-y: auto;
    border-radius: var(--radius-card);
    background: var(--card);
    list-style: none;
  }

  label {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--touch-min);
    padding: 0 var(--space-4);
    color: var(--text);
    cursor: pointer;
  }

  input {
    width: 20px;
    height: 20px;
    margin: 0;
    accent-color: var(--primary);
  }

  label:focus-within {
    box-shadow: var(--focus-ring);
  }
</style>
