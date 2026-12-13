<script lang="ts" module>
  export interface SelectOption {
    value: string;
    label: string;
  }

  /** A group of options under a heading (`<optgroup>`). */
  export interface SelectGroup {
    label: string;
    options: SelectOption[];
  }
</script>

<script lang="ts">
  import caret from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';

  /**
   * A choice among more options than radio rows can hold (time zones, log sources): a native
   * select, so phones show their own picker, with the label, hint and error of {@link TextField}.
   */
  interface Props {
    label: string;
    options: (SelectOption | SelectGroup)[];
    value?: string;
    disabled?: boolean;
    hint?: string;
    error?: string;
    onchange?: (value: string) => void;
  }

  let {
    label,
    options,
    value = $bindable(''),
    disabled = false,
    hint,
    error,
    onchange,
  }: Props = $props();

  const uid = $props.id();
  const selectId = `${uid}-select`;
  const messageId = `${uid}-message`;
  const message = $derived(error ?? hint);
  const caretPaths = phosphorPaths(caret);
</script>

<div class="field">
  <label class="label" for={selectId}>{label}</label>
  <div class="select-shell" class:invalid={Boolean(error)} class:disabled>
    <select
      id={selectId}
      class="select"
      bind:value
      {disabled}
      aria-invalid={error ? 'true' : undefined}
      aria-describedby={message ? messageId : undefined}
      onchange={() => onchange?.(value)}
    >
      {#each options as entry ('options' in entry ? `g:${entry.label}` : `o:${entry.value}`)}
        {#if 'options' in entry}
          <optgroup label={entry.label}>
            {#each entry.options as option (option.value)}
              <option value={option.value}>{option.label}</option>
            {/each}
          </optgroup>
        {:else}
          <option value={entry.value}>{entry.label}</option>
        {/if}
      {/each}
    </select>
    <span class="caret" aria-hidden="true"><Icon paths={caretPaths} size={20} /></span>
  </div>
  {#if message}
    <p id={messageId} class="message" class:error={Boolean(error)}>{message}</p>
  {/if}
</div>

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
    color: var(--text);
  }

  .select-shell {
    position: relative;
    display: flex;
    align-items: center;
    min-height: var(--touch-min);
    border: 1px solid var(--outline);
    border-radius: var(--radius-chip);
    background: var(--key);
    transition: border-color var(--dur-short) var(--ease-standard);
  }

  .select-shell:focus-within {
    border-color: var(--primary);
    outline: 2px solid transparent;
    outline-offset: 2px;
    box-shadow: var(--focus-ring);
  }

  .select-shell.invalid {
    border-color: var(--error);
  }

  .select-shell.disabled {
    opacity: 0.38;
  }

  .select {
    flex: 1;
    min-width: 0;
    min-height: calc(var(--touch-min) - 2px);
    padding: 0 calc(var(--space-3) + 24px) 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-chip);
    outline: none;
    background: transparent;
    color: var(--text);
    font: inherit;
    font-size: var(--size-row);
    appearance: none;
    cursor: pointer;
  }

  .select:disabled {
    cursor: not-allowed;
  }

  /* The native list draws on the system's colours: keep its text readable in the dark theme. */
  .select option,
  .select optgroup {
    background: var(--card);
    color: var(--text);
  }

  .caret {
    position: absolute;
    inset-inline-end: var(--space-3);
    display: inline-flex;
    color: var(--text-variant);
    pointer-events: none;
  }

  .message {
    margin: 0;
    font-size: var(--size-subtitle);
    line-height: 1.4;
    color: var(--text-variant);
  }

  .message.error {
    color: var(--error);
  }
</style>
