<script lang="ts">
  import { t } from '../i18n/index.svelte';
  import Announcer from './Announcer.svelte';

  interface Props {
    label: string;
    /** The buttons' names, "Less: label" and "More: label" when left out. */
    decrementLabel?: string;
    incrementLabel?: string;
    value?: number;
    min?: number;
    max?: number;
    step?: number;
    disabled?: boolean;
    hint?: string;
    onchange?: (value: number) => void;
  }

  let {
    label,
    decrementLabel = t('stepper.less', { label }),
    incrementLabel = t('stepper.more', { label }),
    value = $bindable(0),
    min = 0,
    max,
    step = 1,
    disabled = false,
    hint,
    onchange,
  }: Props = $props();

  const uid = $props.id();
  const inputId = `${uid}-input`;
  const labelId = `${uid}-label`;
  const hintId = `${uid}-hint`;
  const effectiveStep = $derived(step > 0 ? step : 1);

  let draft = $state<string | null>(null);
  /** The value a button just set: the focus is on the button, so nothing else reads it. */
  let stepped = $state('');

  function normalize(candidate: number): number {
    const bounded = Math.min(max ?? Number.POSITIVE_INFINITY, Math.max(min, candidate));
    const stepped = min + Math.round((bounded - min) / effectiveStep) * effectiveStep;
    const clamped = Math.min(max ?? Number.POSITIVE_INFINITY, Math.max(min, stepped));
    return Number(clamped.toFixed(10));
  }

  /** The typed number, or null when the field is blank or holds text a number input cannot read. */
  function draftNumber(): number | null {
    if (draft === null || draft.trim() === '') return null;
    const parsed = Number(draft);
    return Number.isFinite(parsed) ? parsed : null;
  }

  function currentNumber(): number {
    return normalize(draftNumber() ?? value);
  }

  function apply(next: number): void {
    draft = null;

    if (next !== value) {
      value = next;
      onchange?.(next);
    }
  }

  /** Applies what was typed. Leaving the field untouched never rewrites a value it was given. */
  function commit(): void {
    const typed = draftNumber();
    if (typed === null) {
      draft = null;
      return;
    }
    apply(normalize(typed));
  }

  function stepBy(direction: -1 | 1): void {
    if (direction < 0 ? !canDecrement : !canIncrement) {
      return;
    }

    apply(normalize(currentNumber() + direction * effectiveStep));
    stepped = String(value);
  }

  const display = $derived(draft ?? String(value));
  const current = $derived(currentNumber());
  // At a limit the button stays focusable (aria-disabled): disabled, it would lose the focus.
  const canDecrement = $derived(!disabled && current > min);
  const canIncrement = $derived(!disabled && (max === undefined || current < max));
</script>

<div class="stepper" role="group" aria-labelledby={labelId} onfocusout={() => (stepped = '')}>
  <span class="label" id={labelId}>{label}</span>

  <div class="controls">
    <button
      type="button"
      class="step-button"
      aria-label={decrementLabel}
      {disabled}
      aria-disabled={!canDecrement || undefined}
      onclick={() => stepBy(-1)}
    >
      <span class="sign minus" aria-hidden="true"></span>
    </button>

    <input
      id={inputId}
      class="number"
      type="number"
      inputmode="decimal"
      {min}
      {max}
      step={effectiveStep}
      {disabled}
      value={display}
      style:--number-chars={Math.max(3, display.length)}
      aria-labelledby={labelId}
      aria-describedby={hint ? hintId : undefined}
      oninput={(event) => (draft = event.currentTarget.value)}
      onblur={commit}
      onkeydown={(event) => {
        if (event.key === 'Enter') {
          commit();
        }
      }}
    />

    <button
      type="button"
      class="step-button"
      aria-label={incrementLabel}
      {disabled}
      aria-disabled={!canIncrement || undefined}
      onclick={() => stepBy(1)}
    >
      <span class="sign plus" aria-hidden="true"></span>
    </button>
  </div>

  <Announcer message={stepped} />

  {#if hint}
    <span class="hint" id={hintId}>{hint}</span>
  {/if}
</div>

<style>
  .stepper {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }

  .label {
    font-size: var(--size-label);
    font-weight: 500;
    line-height: 1.3;
    color: var(--text);
  }

  .controls {
    display: inline-flex;
    align-items: center;
    align-self: flex-start;
    border: 1px solid var(--outline);
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .step-button {
    display: grid;
    place-items: center;
    width: var(--touch-min);
    height: var(--touch-min);
    margin: 0;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    color: var(--text);
    cursor: pointer;
  }

  @media (hover: hover) {
    .step-button:not(:disabled, [aria-disabled]):hover {
      background: var(--key-raised);
    }
  }

  /* Natively disabled too: by its own prop, or by the fieldset of a page that saves. */
  .step-button:is(:disabled, [aria-disabled]) {
    opacity: 0.38;
    cursor: not-allowed;
  }

  .sign {
    position: relative;
    display: block;
    width: 14px;
    height: 14px;
  }

  .sign::before,
  .sign::after {
    content: '';
    position: absolute;
    top: 50%;
    left: 50%;
    width: 14px;
    height: 2px;
    border-radius: var(--radius-full);
    background: currentColor;
    transform: translate(-50%, -50%);
  }

  .plus::before {
    transform: translate(-50%, -50%) rotate(90deg);
  }

  @media (forced-colors: active) {
    /* Forced colours replace backgrounds with Canvas, which would erase the drawn signs. */
    .sign::before,
    .sign::after {
      forced-color-adjust: none;
      background: ButtonText;
    }

    .step-button:is(:disabled, [aria-disabled]) .sign::before,
    .step-button:is(:disabled, [aria-disabled]) .sign::after {
      background: GrayText;
    }
  }

  .number {
    /* Grows with the digits and the text size instead of clipping them. */
    box-sizing: content-box;
    min-width: 3ch;
    width: calc(var(--number-chars, 3) * 1ch + 1ch);
    height: var(--touch-min);
    padding: 0 var(--space-1);
    border: 0;
    border-right: 1px solid var(--divider);
    border-left: 1px solid var(--divider);
    background: transparent;
    color: var(--text);
    font-family: var(--font-mono);
    font-size: var(--size-row);
    text-align: center;
    appearance: textfield;
    -moz-appearance: textfield;
  }

  .number::-webkit-inner-spin-button,
  .number::-webkit-outer-spin-button {
    margin: 0;
    appearance: none;
  }

  .number:focus-visible {
    box-shadow: var(--focus-ring);
  }

  .hint {
    font-size: var(--size-subtitle);
    line-height: 1.4;
    color: var(--text-variant);
  }
</style>
