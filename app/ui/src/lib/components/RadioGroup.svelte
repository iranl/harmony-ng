<script lang="ts">
  export interface RadioOption {
    value: string | number;
    label: string;
    description?: string;
    disabled?: boolean;
  }

  interface Props {
    label: string;
    options: RadioOption[];
    value?: string | number;
    name?: string;
    disabled?: boolean;
    onchange?: (value: string | number) => void;
  }

  let {
    label,
    options,
    value = $bindable<string | number | undefined>(undefined),
    name,
    disabled = false,
    onchange,
  }: Props = $props();

  const uid = $props.id();
  const groupName = $derived(name ?? `${uid}-radio-group`);
  let groupElement: HTMLDivElement | undefined = $state();

  function optionId(index: number): string {
    return `${uid}-option-${index}`;
  }

  function labelId(index: number): string {
    return `${uid}-label-${index}`;
  }

  function handleChange(event: Event): void {
    const input = event.currentTarget;
    if (!(input instanceof HTMLInputElement)) return;

    const option = options.find((candidate) => String(candidate.value) === input.value);
    if (option) {
      onchange?.(option.value);
    }
  }

  function handleKeydown(event: KeyboardEvent): void {
    const target = event.target;

    if (!(target instanceof HTMLInputElement)) {
      return;
    }

    const keys = ['ArrowDown', 'ArrowRight', 'ArrowUp', 'ArrowLeft', 'Home', 'End'];
    if (!keys.includes(event.key) || !groupElement) {
      return;
    }

    const inputs = Array.from(
      groupElement.querySelectorAll<HTMLInputElement>('input[type="radio"]:not(:disabled)'),
    );
    const current = inputs.indexOf(target);

    if (current === -1) {
      return;
    }

    event.preventDefault();

    let next: number;
    if (event.key === 'Home') {
      next = 0;
    } else if (event.key === 'End') {
      next = inputs.length - 1;
    } else if (event.key === 'ArrowDown' || event.key === 'ArrowRight') {
      next = (current + 1) % inputs.length;
    } else {
      next = (current - 1 + inputs.length) % inputs.length;
    }

    inputs[next]?.focus();
    inputs[next]?.click();
  }
</script>

<!-- The radio inputs are the focus targets; the group container needs no tab stop. -->
<!-- svelte-ignore a11y_interactive_supports_focus -->
<div
  class="radio-group"
  role="radiogroup"
  aria-label={label}
  bind:this={groupElement}
  onkeydown={handleKeydown}
>
  {#each options as option, index (option.value)}
    {@const optionDisabled = disabled || option.disabled}
    <label class="row" class:disabled={optionDisabled} for={optionId(index)}>
      <input
        id={optionId(index)}
        class="radio"
        type="radio"
        name={groupName}
        value={option.value}
        bind:group={value}
        disabled={optionDisabled}
        aria-labelledby={labelId(index)}
        aria-describedby={option.description ? `${uid}-description-${index}` : undefined}
        onchange={handleChange}
      />
      <span class="text">
        <span class="label" id={labelId(index)}>{option.label}</span>
        {#if option.description}
          <span class="description" id={`${uid}-description-${index}`}>{option.description}</span>
        {/if}
      </span>
    </label>
  {/each}
</div>

<style>
  .radio-group {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }

  .row {
    display: flex;
    align-items: flex-start;
    gap: var(--space-3);
    min-height: var(--touch-min);
    padding: var(--space-3);
    border-radius: var(--radius-key);
    cursor: pointer;
  }

  /* Browsers without :has() (Firefox before 121) keep the ring on the radio itself. */
  @supports selector(:has(a)) {
    .row:has(.radio:focus-visible) {
      outline: 2px solid transparent;
      outline-offset: 2px;
      box-shadow: var(--focus-ring);
    }

    .radio:focus-visible {
      outline: none;
      box-shadow: none;
    }
  }

  .row.disabled {
    opacity: 0.38;
    cursor: not-allowed;
  }

  @media (hover: hover) {
    .row:not(.disabled):hover {
      background: var(--key);
    }
  }

  .radio {
    appearance: none;
    flex: 0 0 auto;
    display: grid;
    place-content: center;
    width: 20px;
    height: 20px;
    margin: 1px 0 0;
    border: 2px solid var(--outline);
    border-radius: var(--radius-full);
    background: transparent;
    cursor: inherit;
  }

  .radio:checked {
    border-color: var(--primary);
  }

  .radio:checked::before {
    content: '';
    width: 10px;
    height: 10px;
    border-radius: var(--radius-full);
    background: var(--primary);
  }

  @media (forced-colors: active) {
    .radio {
      forced-color-adjust: none;
      border-color: CanvasText;
      background: Canvas;
    }

    .radio:checked {
      border-color: Highlight;
    }

    .radio:checked::before {
      background: Highlight;
    }
  }

  .text {
    display: flex;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }

  .label {
    font-size: var(--size-row);
    line-height: 1.3;
  }

  .description {
    font-size: var(--size-subtitle);
    line-height: 1.4;
    color: var(--text-variant);
  }
</style>
