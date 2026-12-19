<script lang="ts">
  import eyeSlash from '@phosphor-icons/core/assets/regular/eye-slash.svg?raw';
  import eye from '@phosphor-icons/core/assets/regular/eye.svg?raw';
  import type { HTMLInputAttributes, HTMLTextareaAttributes } from 'svelte/elements';
  import { phosphorPaths } from '../icons/phosphor';
  import Icon from './Icon.svelte';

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
    /** Lines of a multi-line field, such as a code to paste: a text area instead of an input. */
    rows?: number;
    /** Monospaced text without spell checking, for a code. */
    code?: boolean;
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
    rows,
    code = false,
    dir,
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
  // A multi-line field takes the same attributes (name, maxlength, required, handlers…); those
  // only an input has, such as `accept`, mean nothing on it.
  const textareaAttributes = $derived(rest as HTMLTextareaAttributes);
  // A code is typed as it is: a phone keyboard would capitalise or correct it, spellcheck or not.
  const codeAttributes = $derived(
    code ? ({ spellcheck: false, autocapitalize: 'off', autocorrect: 'off' } as const) : {},
  );
  // Values such as addresses and codes retain their technical order. Labels and
  // empty-field hints follow the UI; explicit caller direction takes precedence.
  const valueDirection = $derived(
    dir ??
      (code || ['password', 'email', 'number', 'tel', 'url'].includes(type) ? 'ltr' : undefined),
  );
  const inputType = $derived(type === 'password' && revealed ? 'text' : type);
  const hasPasswordToggle = $derived(
    type === 'password' && Boolean(showPasswordLabel && hidePasswordLabel),
  );
  const toggleLabel = $derived(revealed ? hidePasswordLabel : showPasswordLabel);
  // The icon shows what a press does: the eye shows the password, the struck eye hides it.
  const toggleIcon = $derived(phosphorPaths(revealed ? eyeSlash : eye));
</script>

<div class="field {className}">
  <label class="label" for={inputId}>{label}</label>

  <div class="input-shell" class:invalid={Boolean(error)} class:disabled>
    {#if rows}
      <textarea
        {...textareaAttributes}
        id={inputId}
        class="input multiline"
        class:code
        dir={valueDirection}
        {rows}
        {...codeAttributes}
        bind:value
        {disabled}
        aria-invalid={error ? 'true' : undefined}
        aria-describedby={describedBy}></textarea>
    {:else}
      <input
        {...rest}
        id={inputId}
        class="input"
        class:code
        dir={valueDirection}
        type={inputType}
        {...codeAttributes}
        bind:value
        {disabled}
        aria-invalid={error ? 'true' : undefined}
        aria-describedby={describedBy}
      />
    {/if}

    {#if hasPasswordToggle}
      <button
        type="button"
        class="toggle"
        {disabled}
        aria-label={toggleLabel}
        title={toggleLabel}
        onclick={() => (revealed = !revealed)}
      >
        <Icon paths={toggleIcon} size={20} />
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

  .multiline {
    padding: var(--space-3);
    resize: vertical;
  }

  .code {
    font-family: var(--font-mono);
    font-size: var(--size-caption);
  }

  .input::placeholder {
    color: var(--text-variant);
  }

  .input:focus-visible {
    box-shadow: none;
  }

  .toggle {
    display: grid;
    place-items: center;
    align-self: stretch;
    min-width: var(--touch-min);
    padding: 0;
    border: 0;
    border-radius: 0 var(--radius-chip) var(--radius-chip) 0;
    background: transparent;
    color: var(--text-variant);
    cursor: pointer;
  }

  .toggle:hover:not(:disabled) {
    color: var(--text);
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
  .input::placeholder {
    text-align: start;
  }
  :global(html[dir='rtl']) .input:placeholder-shown {
    text-align: right;
  }
</style>
