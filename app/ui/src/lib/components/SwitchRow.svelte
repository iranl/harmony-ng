<script lang="ts">
  interface Props {
    label: string;
    description?: string;
    checked?: boolean;
    disabled?: boolean;
    onchange?: (checked: boolean) => void;
  }

  let {
    label,
    description,
    checked = $bindable(false),
    disabled = false,
    onchange,
  }: Props = $props();

  const uid = $props.id();
  const labelId = `${uid}-label`;
  const descriptionId = `${uid}-description`;

  function toggle(): void {
    if (disabled) {
      return;
    }

    checked = !checked;
    onchange?.(checked);
  }
</script>

<button
  type="button"
  class="switch-row"
  role="switch"
  aria-checked={checked}
  aria-labelledby={labelId}
  aria-describedby={description ? descriptionId : undefined}
  {disabled}
  onclick={toggle}
>
  <span class="text">
    <span class="label" id={labelId}>{label}</span>
    {#if description}
      <span class="description" id={descriptionId}>{description}</span>
    {/if}
  </span>

  <span class="track" class:on={checked} aria-hidden="true">
    <span class="thumb"></span>
  </span>
</button>

<style>
  .switch-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-4);
    width: 100%;
    min-height: var(--row-min);
    margin: 0;
    padding: var(--space-2) var(--space-4);
    border: 0;
    border-radius: var(--radius-key);
    background: transparent;
    color: var(--text);
    text-align: start;
    cursor: pointer;
  }

  .switch-row:disabled {
    opacity: 0.38;
    cursor: not-allowed;
  }

  @media (hover: hover) {
    .switch-row:not(:disabled):hover {
      background: var(--key);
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

  .track {
    flex: 0 0 auto;
    display: flex;
    align-items: center;
    width: 52px;
    height: 32px;
    padding: 4px;
    border-radius: var(--radius-full);
    background: var(--key-raised);
    transition: background-color var(--dur-short) var(--ease-standard);
  }

  .track.on {
    background: var(--primary);
  }

  .thumb {
    width: 24px;
    height: 24px;
    border-radius: var(--radius-full);
    background: var(--text);
    transition: transform var(--dur-short) var(--ease-standard);
  }

  .track.on .thumb {
    background: var(--on-primary);
    transform: translateX(20px);
  }

  /* Forced colours would paint the track and the thumb alike; keep on and off apart. */
  @media (forced-colors: active) {
    .track {
      forced-color-adjust: none;
      outline: 1px solid CanvasText;
      outline-offset: -1px;
      background: Canvas;
    }

    .thumb {
      background: CanvasText;
    }

    .track.on {
      background: Highlight;
    }

    .track.on .thumb {
      background: HighlightText;
    }
  }
</style>
