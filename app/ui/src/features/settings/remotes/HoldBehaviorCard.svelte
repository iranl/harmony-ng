<script lang="ts">
  import { onDestroy } from 'svelte';
  import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
  import {
    clampDoublePressMs,
    clampLongPressMs,
    HOLD_TIMING_PRESETS,
    matchingTimingPreset,
  } from '../../devices/hold-behavior';
  import { DOUBLE_PRESS_MS, LONG_PRESS_MS } from './remote-config';

  /**
   * Visual hold & multi-press timing configurator with preset chips, smooth sliders,
   * and an interactive "Press & hold to test" tactile pad so users can feel the exact
   * tap, double-press, long-press, and hold-to-repeat rhythm before saving.
   */
  interface Props {
    longPressMs: number;
    doublePressMs: number;
    /** Whether the target command repeats while held (changes test-pad feedback). */
    repeats?: boolean;
    /** Compact layout for modal sheets (BindingEditor, ScreenButtonSheet). */
    compact?: boolean;
    onchange?: (next: { longPressMs: number; doublePressMs: number }) => void;
  }

  let {
    longPressMs = $bindable(),
    doublePressMs = $bindable(),
    repeats = true,
    compact = false,
    onchange,
  }: Props = $props();

  const presetLabels: Readonly<Record<'fast' | 'standard' | 'deliberate', MessageKey>> = {
    fast: 'hold_ui.preset_fast',
    standard: 'hold_ui.preset_standard',
    deliberate: 'hold_ui.preset_deliberate',
  };

  const activePreset = $derived(matchingTimingPreset(longPressMs, doublePressMs));

  function applyTiming(nextLong: number, nextDouble: number): void {
    const l = clampLongPressMs(nextLong);
    const d = clampDoublePressMs(nextDouble);
    longPressMs = l;
    doublePressMs = d;
    onchange?.({ longPressMs: l, doublePressMs: d });
  }

  // Interactive test pad state machine (mirrors docs/INPUT_MODEL.md)
  let holding = $state(false);
  let progress = $state(0);
  let status = $state<string>('');
  let statusTone = $state<'idle' | 'tap' | 'double' | 'long' | 'repeat'>('idle');
  let repeatCount = 0;
  let downAt = 0;
  let rafId = 0;
  let doubleTimer: ReturnType<typeof setTimeout> | undefined;
  let repeatTimer: ReturnType<typeof setInterval> | undefined;
  let longFired = false;
  let waitingDouble = false;

  function clearTimers(): void {
    if (rafId) {
      cancelAnimationFrame(rafId);
      rafId = 0;
    }
    if (doubleTimer) {
      clearTimeout(doubleTimer);
      doubleTimer = undefined;
    }
    if (repeatTimer) {
      clearInterval(repeatTimer);
      repeatTimer = undefined;
    }
  }

  onDestroy(clearTimers);

  function tick(): void {
    if (!holding) return;
    const elapsed = performance.now() - downAt;
    progress = Math.min(1, elapsed / Math.max(1, longPressMs));
    if (elapsed >= longPressMs && !longFired) {
      longFired = true;
      if (repeats) {
        repeatCount = 1;
        statusTone = 'repeat';
        status = t('hold_ui.test_long_repeat', { count: repeatCount });
        repeatTimer = setInterval(() => {
          repeatCount += 1;
          status = t('hold_ui.test_long_repeat', { count: repeatCount });
        }, 220);
      } else {
        statusTone = 'long';
        status = t('hold_ui.test_long');
      }
    }
    if (progress < 1) {
      rafId = requestAnimationFrame(tick);
    }
  }

  function onPadDown(event: PointerEvent): void {
    if (event.button !== 0) return;
    if (waitingDouble) {
      clearTimers();
      waitingDouble = false;
      holding = true;
      longFired = false;
      progress = 0;
      downAt = performance.now();
      statusTone = 'double';
      status = t('hold_ui.test_double');
      return;
    }
    clearTimers();
    holding = true;
    longFired = false;
    repeatCount = 0;
    progress = 0;
    downAt = performance.now();
    statusTone = 'idle';
    status = t('hold_ui.test_holding');
    rafId = requestAnimationFrame(tick);
  }

  function onPadUp(): void {
    if (!holding) return;
    holding = false;
    if (rafId) {
      cancelAnimationFrame(rafId);
      rafId = 0;
    }
    if (repeatTimer) {
      clearInterval(repeatTimer);
      repeatTimer = undefined;
    }
    if (statusTone === 'double') {
      progress = 0;
      return;
    }
    if (longFired) {
      progress = 1;
      setTimeout(() => {
        if (!holding) progress = 0;
      }, 300);
      return;
    }
    progress = 0;
    waitingDouble = true;
    doubleTimer = setTimeout(() => {
      waitingDouble = false;
      statusTone = 'tap';
      status = t('hold_ui.test_tap');
    }, doublePressMs);
  }

  function onPadCancel(): void {
    holding = false;
    progress = 0;
    if (rafId) {
      cancelAnimationFrame(rafId);
      rafId = 0;
    }
    if (repeatTimer) {
      clearInterval(repeatTimer);
      repeatTimer = undefined;
    }
  }
</script>

<div class="hold-card" class:compact>
  <div class="presets" role="group" aria-label={t('hold_ui.presets_label')}>
    {#each HOLD_TIMING_PRESETS as preset (preset.id)}
      <button
        type="button"
        class="preset-chip"
        class:active={activePreset === preset.id}
        aria-pressed={activePreset === preset.id}
        onclick={() => applyTiming(preset.longPressMs, preset.doublePressMs)}
      >
        <span class="chip-name">{t(presetLabels[preset.id])}</span>
        <span class="chip-ms">{preset.longPressMs}/{preset.doublePressMs} ms</span>
      </button>
    {/each}
    <span class="preset-chip custom" class:active={activePreset === 'custom'}>
      <span class="chip-name">{t('hold_ui.preset_custom')}</span>
    </span>
  </div>

  <div class="sliders">
    <div class="slider-row">
      <div class="slider-head">
        <label for="hold-long-ms">{t('remotes.long_press_ms')}</label>
        <div class="ms-stepper">
          <button
            type="button"
            class="step-btn"
            aria-label={t('remote_settings.long_press_shorter')}
            disabled={longPressMs <= LONG_PRESS_MS.min}
            onclick={() => applyTiming(longPressMs - 50, doublePressMs)}
          >
            −
          </button>
          <span class="ms-pill">{longPressMs} ms</span>
          <button
            type="button"
            class="step-btn"
            aria-label={t('remote_settings.long_press_longer')}
            disabled={longPressMs >= LONG_PRESS_MS.max}
            onclick={() => applyTiming(longPressMs + 50, doublePressMs)}
          >
            +
          </button>
        </div>
      </div>
      <input
        id="hold-long-ms"
        type="range"
        min={LONG_PRESS_MS.min}
        max={LONG_PRESS_MS.max}
        step={50}
        value={longPressMs}
        oninput={(e) => applyTiming(Number(e.currentTarget.value), doublePressMs)}
      />
    </div>

    <div class="slider-row">
      <div class="slider-head">
        <label for="hold-double-ms">{t('remotes.double_press_ms')}</label>
        <div class="ms-stepper">
          <button
            type="button"
            class="step-btn"
            aria-label={t('remote_settings.double_press_shorter')}
            disabled={doublePressMs <= DOUBLE_PRESS_MS.min}
            onclick={() => applyTiming(longPressMs, doublePressMs - 10)}
          >
            −
          </button>
          <span class="ms-pill">{doublePressMs} ms</span>
          <button
            type="button"
            class="step-btn"
            aria-label={t('remote_settings.double_press_longer')}
            disabled={doublePressMs >= DOUBLE_PRESS_MS.max}
            onclick={() => applyTiming(longPressMs, doublePressMs + 10)}
          >
            +
          </button>
        </div>
      </div>
      <input
        id="hold-double-ms"
        type="range"
        min={DOUBLE_PRESS_MS.min}
        max={DOUBLE_PRESS_MS.max}
        step={10}
        value={doublePressMs}
        oninput={(e) => applyTiming(longPressMs, Number(e.currentTarget.value))}
      />
    </div>
  </div>

  <button
    type="button"
    class="test-pad"
    class:holding
    data-tone={statusTone}
    onpointerdown={onPadDown}
    onpointerup={onPadUp}
    onpointerleave={onPadCancel}
    onpointercancel={onPadCancel}
    oncontextmenu={(e) => e.preventDefault()}
  >
    <span class="fill" style={`width: ${Math.round(progress * 100)}%`} aria-hidden="true"></span>
    <span class="pad-label">
      {status || t('hold_ui.test_prompt')}
    </span>
  </button>
</div>

<style>
  .hold-card {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    padding: var(--space-3);
    border: 1px solid var(--divider);
    border-radius: var(--radius-card, 12px);
    background: color-mix(in srgb, var(--surface-variant, var(--canvas)) 55%, transparent);
  }

  .hold-card.compact {
    padding: var(--space-3);
  }

  .presets {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }

  .preset-chip {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    padding: 6px 10px;
    border: 1px solid var(--divider);
    border-radius: 999px;
    background: transparent;
    color: var(--text);
    font: inherit;
    font-size: var(--size-caption);
    cursor: pointer;
    transition:
      background-color var(--dur-short) var(--ease-standard),
      border-color var(--dur-short) var(--ease-standard);
  }

  .preset-chip.custom {
    cursor: default;
    opacity: 0.7;
  }

  .preset-chip.active {
    border-color: var(--accent, var(--primary, #38bdf8));
    background: color-mix(in srgb, var(--accent, var(--primary, #38bdf8)) 18%, transparent);
    color: var(--text);
    opacity: 1;
  }

  .chip-name {
    font-weight: 600;
  }

  .chip-ms {
    color: var(--text-variant);
    font-variant-numeric: tabular-nums;
  }

  .sliders {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
    gap: var(--space-3);
  }

  .slider-row {
    display: flex;
    flex-direction: column;
    gap: 6px;
    font-size: var(--size-caption);
    color: var(--text-variant);
  }

  .slider-head {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: var(--space-2);
  }

  .ms-stepper {
    display: inline-flex;
    align-items: center;
    gap: 6px;
  }

  .step-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 24px;
    height: 24px;
    border: 1px solid var(--divider);
    border-radius: 6px;
    background: transparent;
    color: var(--text);
    font: inherit;
    font-weight: 600;
    cursor: pointer;
  }

  .step-btn:disabled {
    opacity: 0.4;
    cursor: not-allowed;
  }

  .ms-pill {
    font-variant-numeric: tabular-nums;
    font-weight: 600;
    color: var(--text);
  }

  input[type='range'] {
    width: 100%;
    accent-color: var(--accent, var(--primary, #38bdf8));
  }

  .test-pad {
    position: relative;
    overflow: hidden;
    min-height: 44px;
    padding: 10px 14px;
    border: 1px dashed var(--divider);
    border-radius: 10px;
    background: var(--surface, rgba(255, 255, 255, 0.04));
    color: var(--text);
    font: inherit;
    font-size: var(--size-subtitle);
    font-weight: 500;
    cursor: pointer;
    user-select: none;
    -webkit-user-select: none;
    touch-action: none;
    transition: border-color var(--dur-short) var(--ease-standard);
  }

  .test-pad.holding {
    border-style: solid;
    border-color: var(--accent, var(--primary, #38bdf8));
  }

  .test-pad[data-tone='long'],
  .test-pad[data-tone='repeat'] {
    border-style: solid;
    border-color: #22c55e;
  }

  .test-pad[data-tone='double'] {
    border-style: solid;
    border-color: #a855f7;
  }

  .fill {
    position: absolute;
    inset: 0 auto 0 0;
    background: color-mix(in srgb, var(--accent, var(--primary, #38bdf8)) 26%, transparent);
    pointer-events: none;
    transition: width 30ms linear;
  }

  .pad-label {
    position: relative;
    z-index: 1;
  }
</style>
