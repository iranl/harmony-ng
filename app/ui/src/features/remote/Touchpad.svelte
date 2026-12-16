<script lang="ts">
  import { SvelteSet } from 'svelte/reactivity';
  import Button from '../../lib/components/Button.svelte';
  import SelectField from '../../lib/components/SelectField.svelte';
  import { appSnackbar } from '../../lib/components/snackbar.svelte.js';
  import { t } from '../../lib/i18n/index.svelte';
  import {
    btHostTakesMouse,
    sendBtMouse,
    type BtHub,
    type BtMouseButton,
  } from '../../lib/services/bluetooth';
  import type { KeyValueStorage } from '../../lib/services/storage';
  import type { Device } from '../../lib/services/types';
  import { errorMessage } from '../../lib/util/errors';
  import { btRemoteKey, deviceHost, TOUCHPAD_SHORTCUTS } from './bt-keys';
  import type { BtSender } from './bt-sender.svelte';
  import RemoteKeyButton from './RemoteKey.svelte';
  import {
    MouseStream,
    saveSpeed,
    savedSpeed,
    SCROLL_ZONE_PX,
    TOUCHPAD_SPEEDS,
    TouchGesture,
    WheelSteps,
  } from './touchpad';

  /**
   * The touchpad mode (docs/UI_DESIGN.md 7.3, UI_INVENTORY 3.20, 9.05): drag to move, tap to
   * click, the right-hand strip or two fingers to scroll; the three buttons, the wheel buttons and
   * the speed, which is kept; the last move under it; the quick shortcuts.
   */
  interface Props {
    device: Device;
    sender: Pick<BtSender, 'send'>;
    ws: BtHub;
    storage: KeyValueStorage;
  }

  let { device, sender, ws, storage }: Props = $props();

  const hintId = $props.id();

  // The storage is the app's for the screen's life.
  // svelte-ignore state_referenced_locally
  let speed = $state(savedSpeed(storage));
  /** The last move, or what the last tap or button did. */
  let readout = $state('');
  let ripple = $state<{ x: number; y: number } | null>(null);

  // A host without the mouse page drops every report without a word.
  const takesMouse = $derived(btHostTakesMouse(ws.btStatus, deviceHost(device)));
  const wheelSteps = new WheelSteps();

  const stream = new MouseStream(
    (report) => sendBtMouse(ws, report, deviceHost(device)),
    (error) => appSnackbar().show(t('bt_input.mouse_failed', { error: errorMessage(error) })),
  );

  /** The fingers or the mouse button down on the surface, first one first. */
  const pointers = new SvelteSet<number>();
  let gesture: TouchGesture | null = null;

  function down(event: PointerEvent): void {
    if (event.pointerType === 'mouse' && event.button !== 0) return;
    const surface = event.currentTarget as HTMLElement;
    surface.setPointerCapture?.(event.pointerId);
    pointers.add(event.pointerId);
    const box = surface.getBoundingClientRect();
    ripple = { x: event.clientX - box.left, y: event.clientY - box.top };
    // A second finger turns the touch into a scroll; it starts no gesture of its own.
    if (pointers.size > 1) return;
    gesture = new TouchGesture(
      event.clientX,
      event.clientY,
      event.timeStamp,
      event.clientX >= box.right - SCROLL_ZONE_PX,
    );
  }

  function move(event: PointerEvent): void {
    if (!gesture || !pointers.has(event.pointerId)) return;
    const box = (event.currentTarget as HTMLElement).getBoundingClientRect();
    ripple = {
      x: Math.max(0, Math.min(box.width, event.clientX - box.left)),
      y: Math.max(0, Math.min(box.height, event.clientY - box.top)),
    };
    // Two fingers move together: the first one's travel is the scroll.
    if (event.pointerId !== pointers.values().next().value) return;
    const out = gesture.move(event.clientX, event.clientY, speed, pointers.size);
    if (!out) return;
    if ('wheel' in out) {
      stream.scroll(out.wheel);
      return;
    }
    stream.move(out.dx, out.dy);
    readout = t('bt_input.mouse_moved', { dx: out.dx, dy: out.dy });
  }

  function up(event: PointerEvent): void {
    if (!pointers.delete(event.pointerId)) return;
    const tapped = pointers.size === 0 && (gesture?.tapped(event.timeStamp) ?? false);
    end();
    if (tapped) click('left', t('bt_input.mouse_tapped'));
  }

  function cancel(event: PointerEvent): void {
    if (pointers.delete(event.pointerId)) end();
  }

  /**
   * A finger lifted ends the gesture: the one left would carry on from where the other one was,
   * a jump. It does nothing more until every finger is up and a new touch starts.
   */
  function end(): void {
    gesture = null;
    if (pointers.size === 0) ripple = null;
  }

  function wheel(event: WheelEvent): void {
    event.preventDefault();
    const steps = wheelSteps.add(event);
    if (steps !== 0) stream.scroll(steps);
  }

  function click(button: BtMouseButton, said: string): void {
    stream.click(button);
    readout = said;
  }

  const BUTTONS = [
    { button: 'left', label: 'bt_input.mouse_left' },
    { button: 'middle', label: 'bt_input.mouse_middle' },
    { button: 'right', label: 'bt_input.mouse_right' },
  ] as const;
</script>

<div class="touchpad">
  {#if !takesMouse}
    <p class="no-mouse" role="status">{t('bt_input.no_mouse_page', { device: device.name })}</p>
  {/if}
  <!-- The surface is a pointer area; its buttons below do the same from a keyboard. -->
  <div
    class="surface"
    class:touching={ripple !== null}
    role="application"
    aria-label={t('bt_input.touchpad')}
    aria-describedby={hintId}
    onpointerdown={down}
    onpointermove={move}
    onpointerup={up}
    onpointercancel={cancel}
    onwheel={wheel}
    oncontextmenu={(event) => event.preventDefault()}
  >
    <p id={hintId} class="hint">{t('bt_input.touchpad_hint')}</p>
    <div class="scroll-zone" aria-hidden="true">{t('bt_input.scroll_zone')}</div>
    {#if ripple}
      <span class="ripple" style:left={`${ripple.x}px`} style:top={`${ripple.y}px`}></span>
    {/if}
  </div>

  <div class="buttons">
    {#each BUTTONS as { button, label } (button)}
      <Button variant="tonal" onclick={() => click(button, t(label))}>{t(label)}</Button>
    {/each}
  </div>

  <div class="line">
    <Button variant="outlined" size="small" onclick={() => stream.scroll(1)}>
      {t('bt_input.scroll_up')}
    </Button>
    <Button variant="outlined" size="small" onclick={() => stream.scroll(-1)}>
      {t('bt_input.scroll_down')}
    </Button>
    <!-- Not a live region: it changes with every move. -->
    <p class="readout">{readout}</p>
  </div>

  <SelectField
    label={t('bt_input.speed')}
    options={TOUCHPAD_SPEEDS.map((value) => ({
      value: String(value),
      label: t('bt_input.speed_value', { speed: value }),
    }))}
    value={String(speed)}
    onchange={(value) => {
      speed = Number(value);
      saveSpeed(storage, speed);
    }}
  />

  <div class="shortcuts">
    {#each TOUCHPAD_SHORTCUTS as bt (bt.code)}
      <RemoteKeyButton key={btRemoteKey(bt, device)} {sender} />
    {/each}
  </div>
</div>

<style>
  .no-mouse {
    margin: 0;
    color: var(--error);
    font-size: var(--size-subtitle);
  }

  .touchpad {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .surface {
    position: relative;
    height: 260px;
    overflow: hidden;
    border-radius: var(--radius-card);
    background: var(--key);
    touch-action: none;
    user-select: none;
    -webkit-user-select: none;
    cursor: crosshair;
  }

  .surface.touching {
    background: var(--key-raised);
  }

  .hint {
    position: absolute;
    inset: 0 48px 0 0;
    display: flex;
    align-items: center;
    justify-content: center;
    margin: 0;
    padding: var(--space-4);
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    text-align: center;
    pointer-events: none;
  }

  .scroll-zone {
    position: absolute;
    inset: 0 0 0 auto;
    display: flex;
    align-items: center;
    justify-content: center;
    width: 48px;
    border-left: 1px dashed var(--outline);
    color: var(--text-variant);
    font-size: var(--size-caption);
    writing-mode: vertical-rl;
    pointer-events: none;
  }

  .ripple {
    position: absolute;
    width: 40px;
    height: 40px;
    margin: -20px 0 0 -20px;
    border-radius: var(--radius-full);
    background: var(--primary);
    opacity: 0.3;
    pointer-events: none;
  }

  .buttons {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-2);
  }

  .line {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  .readout {
    flex: 1;
    margin: 0;
    color: var(--text-variant);
    font-size: var(--size-subtitle);
    font-variant-numeric: tabular-nums;
    text-align: end;
  }

  .shortcuts {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(88px, 1fr));
    gap: var(--space-2);
  }
</style>
