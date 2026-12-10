<script lang="ts">
  import type { HTMLInputAttributes } from 'svelte/elements';

  type InputType = 'text' | 'password' | 'email' | 'number' | 'search' | 'tel' | 'url';

  interface BaseProps extends Omit<
    HTMLInputAttributes,
    'value' | 'type' | 'id' | 'disabled' | 'class'
  > {
    label: string;
    id?: string;
    value?: string | number;
    disabled?: boolean;
    hint?: string;
    error?: string;
    class?: string;
  }

  /** A password field always has its show/hide toggle, so both of its labels are required. */
  type Props = BaseProps &
    (
      | {
          type?: Exclude<InputType, 'password'>;
          showPasswordLabel?: never;
          hidePasswordLabel?: never;
        }
      | { type: 'password'; showPasswordLabel: string; hidePasswordLabel: string }
    );

  let {
    label,
    id,
    value = $bindable(''),
    type = 'text',
    disabled = false,
    hint,
    error,
    showPasswordLabel,
    hidePasswordLabel,
    class: className = '',
    'aria-describedby': describedByProp,
    ...rest
  }: Props = $props();

  const uid = $props.id();
  const inputId = $derived(id ?? `${uid}-input`);
  const messageId = `${uid}-message`;

  let revealed = $state(false);

  const message = $derived(error ?? hint);
  // The caller's own description is kept next to the field's hint or error.
  const describedBy = $derived(
    [describedByProp, message ? messageId : undefined].filter(Boolean).join(' ') || undefined,
  );
  const inputType = $derived(type === 'password' && revealed ? 'text' : type);
  const hasPasswordToggle = $derived(
    type === 'password' && Boolean(showPasswordLabel && hidePasswordLabel),
  );
  const toggleLabel = $derived(revealed ? hidePasswordLabel : showPasswordLabel);
</script>

<div class="field {className}">
  <label class="label" for={inputId}>{label}</label>

  <div class="input-shell" class:invalid={Boolean(error)} class:disabled>
    <input
      {...rest}
      id={inputId}
      class="input"
      type={inputType}
      bind:value
      {disabled}
      aria-invalid={error ? 'true' : undefined}
      aria-describedby={describedBy}
    />

    {#if hasPasswordToggle}
      <button
        type="button"
        class="toggle"
        {disabled}
        aria-label={toggleLabel}
        onclick={() => (revealed = !revealed)}
      >
        {toggleLabel}
      </button>
    {/if}
  </div>

  {#if message}
    <p id={messageId} class="message" class:error={Boolean(error)}>
      {message}
    </p>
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

  .input-shell {
    display: flex;
    align-items: center;
    min-height: var(--touch-min);
    border: 1px solid var(--outline);
    border-radius: var(--radius-chip);
    background: var(--key);
    transition: border-color var(--dur-short) var(--ease-standard);
  }

  .input-shell:focus-within {
    border-color: var(--primary);
    outline: 2px solid transparent;
    outline-offset: 2px;
    box-shadow: var(--focus-ring);
  }

  .input-shell.invalid {
    border-color: var(--error);
  }

  .input-shell.disabled {
    opacity: 0.38;
  }

  .input {
    flex: 1;
    min-width: 0;
    min-height: calc(var(--touch-min) - 2px);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-chip);
    outline: none;
    background: transparent;
    color: var(--text);
    font-size: var(--size-row);
  }

  .input::placeholder {
    color: var(--text-variant);
  }

  .input:focus-visible {
    box-shadow: none;
  }

  .toggle {
    align-self: stretch;
    min-width: var(--touch-min);
    padding: 0 var(--space-3);
    border: 0;
    border-left: 1px solid var(--divider);
    border-radius: 0 var(--radius-chip) var(--radius-chip) 0;
    background: transparent;
    color: var(--primary);
    font-size: var(--size-label);
    font-weight: 500;
    cursor: pointer;
  }

  .toggle:disabled {
    cursor: not-allowed;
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
