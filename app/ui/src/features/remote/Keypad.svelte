<script lang="ts">
  import type { Snippet } from 'svelte';
  import SectionLabel from '../../lib/components/SectionLabel.svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import { t } from '../../lib/i18n/index.svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { KeyPress } from './key-press';
  import type { KeyRole, RemoteKey } from './keys';
  import RemoteKeyButton from './RemoteKey.svelte';
  import { usableSections, type WebRemote } from './web-layout';

  /**
   * The keys of a remote (docs/UI_DESIGN.md 7.3): the block, which is the D-pad ring with OK over
   * the volume row and shows every key, inactive when nothing answers it; then the grid, sections of
   * four keys a row.
   */
  interface Props {
    remote: WebRemote;
    /** The block and the grid on a page each. */
    split?: boolean;
    /** The grid beside the block, where the window has the room. */
    wide?: boolean;
    sender: Pick<CommandSender, 'send'>;
    /** The status line, under the block. */
    status: Snippet;
    /** What follows the last section. */
    actions: Snippet;
    onpreview?: (text: string | null) => void;
  }

  let { remote, split = false, wide = false, sender, status, actions, onpreview }: Props = $props();
  const TAP_SLOP = 12;
  const SWIPE_DISTANCE = 65;
  const SWIPE_AXIS_RATIO = 1.5;
  const tabsId = $props.id();
  const panelId = tabsId + '-panel';
  type Page = 'block' | 'grid';
  let page = $state<Page>('block');
  const paged = $derived(split && remote.block !== null);
  const sections = $derived(usableSections(remote.sections));
  let touchStart: Touch | null = null;
  let swipeKey: Element | null = null;
  function changePage(next: Page): void {
    letGoAll();
    // Removing the touched key can detach it before its touchend reaches the stage.
    touchStart = null;
    swipeKey = null;
    page = next;
  }
  function swipeStart(event: TouchEvent): void {
    if (touchStart) return;
    touchStart = event.changedTouches[0];
    swipeKey = event.target instanceof Element ? event.target.closest('button') : null;
  }

  function swipe(event: TouchEvent): void {
    if (!touchStart) return;
    const point = Array.from(event.changedTouches).find(
      (t) => t.identifier === touchStart?.identifier,
    );
    if (!point) return;
    const dx = point.clientX - touchStart.clientX;
    const dy = point.clientY - touchStart.clientY;
    const horizontal = Math.abs(dx) > Math.abs(dy) * SWIPE_AXIS_RATIO;
    if (event.type === 'touchmove') {
      // A wide key can contain a whole swipe. Cancel before pointerup sends its tap.
      if (swipeKey && horizontal && Math.abs(dx) > TAP_SLOP) {
        swipeKey.dispatchEvent(new Event('pointercancel', { bubbles: true }));
        swipeKey = null;
      }
      return;
    }
    touchStart = null;
    swipeKey = null;
    if (event.type === 'touchend' && horizontal && Math.abs(dx) > SWIPE_DISTANCE)
      changePage(dx < 0 ? 'grid' : 'block');
  }

  const hintId = tabsId + '-hint';

  /**
   * The keyboard keys that press remote keys while the keypad has the focus (docs/UI_DESIGN.md
   * 10.1). Enter is OK on the keypad or its stage: on one of its keys it presses that key.
   */
  const KEYBOARD: Readonly<Record<string, KeyRole>> = {
    PageUp: 'pageUp',
    PageDown: 'pageDown',
    ArrowUp: 'up',
    ArrowDown: 'down',
    ArrowLeft: 'left',
    ArrowRight: 'right',
    Enter: 'select',
    Backspace: 'back',
    Escape: 'back',
    MediaPlayPause: 'play',
    MediaPlay: 'play',
    MediaPause: 'pause',
    MediaStop: 'stop',
    MediaRewind: 'rewind',
    MediaFastForward: 'fastForward',
    MediaTrackPrevious: 'rewind',
    MediaTrackNext: 'fastForward',
    AudioVolumeUp: 'volumeUp',
    AudioVolumeDown: 'volumeDown',
    AudioVolumeMute: 'mute',
  };

  /** The keyboard keys held down, each pressing its remote key until it is let go. */
  const held: Partial<Record<string, KeyPress>> = {};

  function letGo(code: string, how: 'release' | 'cancel' | 'leave'): void {
    held[code]?.[how]();
    delete held[code];
  }

  function letGoAll(how: 'cancel' | 'leave' = 'cancel'): void {
    for (const code of Object.keys(held)) letGo(code, how);
  }

  function keydown(event: KeyboardEvent): void {
    if (event.defaultPrevented) return;
    const role = KEYBOARD[event.key];
    // A shortcut is the browser's: Alt+Left goes back, Ctrl+Backspace deletes a word.
    if (!role || event.altKey || event.ctrlKey || event.metaKey) return;
    if (
      event.key === 'Enter' &&
      event.target !== event.currentTarget &&
      !(event.target instanceof HTMLElement && event.target.id === panelId)
    )
      return;
    const key = remote.key(role);
    // A hidden block leaves the browser its keys, as do page keys no device has.
    if (!key || (!key.binding && (role === 'pageUp' || role === 'pageDown'))) return;
    const { binding, label, repeats } = key;
    event.preventDefault();
    // The keyboard's own repeat: the key is still down, and the press repeats it already.
    if (event.repeat || held[event.key]) return;
    if (!binding) return;
    const press = new KeyPress(
      (action) =>
        sender.send(binding.device, binding.command, { action, label, value: binding.value }),
      repeats,
    );
    held[event.key] = press;
    press.press();
  }

  function keyup(event: KeyboardEvent): void {
    letGo(event.key, 'release');
  }

  // Focus that leaves the keypad, or a page left for another window, tab or app, lets every key
  // go: its keyup goes elsewhere.
  function focusout(event: FocusEvent): void {
    const keypad = event.currentTarget as HTMLElement;
    if (!keypad.contains(event.relatedTarget as Node | null)) letGoAll();
  }

  function hidden(): void {
    if (document.visibilityState === 'hidden') letGoAll('leave');
  }

  $effect(() => () => letGoAll());
</script>

<svelte:window onblur={() => letGoAll()} onpagehide={() => letGoAll('leave')} />
<svelte:document onvisibilitychange={hidden} />

<!-- The keypad is one group with named keys, and takes the focus itself to map the arrow keys,
     Enter, Backspace and Escape to the D-pad, OK and Back (UI_DESIGN.md 10.1, 12). -->
<!-- svelte-ignore a11y_no_noninteractive_tabindex, a11y_no_noninteractive_element_interactions -->
<div
  class="keypad"
  class:beside={wide && !paged && remote.block !== null}
  role="group"
  aria-label={t('remote.keypad')}
  aria-describedby={hintId}
  tabindex="0"
  onkeydown={keydown}
  onkeyup={keyup}
  onfocusout={focusout}
>
  <p id={hintId} class="hint">{t('remote.keypad_hint')}</p>

  {#if paged}
    <SegmentedTabs
      id={tabsId}
      label={t('remote.control_page')}
      segments={[
        { id: 'block', label: t('remote.navigation_page') },
        { id: 'grid', label: t('remote.other_keys') },
      ]}
      selected={page}
      onselect={(id) => changePage(id as Page)}
      panelId={() => panelId}
    />
    <div
      class="stage"
      id={panelId}
      role="tabpanel"
      tabindex="-1"
      aria-labelledby={segmentTabId(tabsId, page)}
      ontouchstart={swipeStart}
      ontouchmove={swipe}
      ontouchend={swipe}
      ontouchcancel={swipe}
    >
      {#if page === 'block'}{@render dpad()}{:else}{@render grid()}{/if}
    </div>
    {@render volume()}
    {@render status()}
    {@render actions()}
  {:else}
    <div class="block">
      {@render dpad()}
      {@render volume()}
      {@render status()}
    </div>
    <div class="grid">
      {@render grid()}
      {@render actions()}
    </div>
  {/if}
</div>

{#snippet dpad()}
  {#if remote.block}
    <div class="dpad">
      <div class="up">{@render key(remote.block.up, 'segment')}</div>
      <div class="left">{@render key(remote.block.left, 'segment')}</div>
      <div class="ok">{@render key(remote.block.select, 'round')}</div>
      <div class="right">{@render key(remote.block.right, 'segment')}</div>
      <div class="down">{@render key(remote.block.down, 'segment')}</div>
    </div>
  {/if}
{/snippet}

{#snippet volume()}
  {#if remote.block}
    <div class="volume" role="group" aria-label={t('remote.volume_overline')}>
      {@render key(remote.block.volumeDown)}
      {@render key(remote.block.mute)}
      {@render key(remote.block.volumeUp)}
    </div>
  {/if}
{/snippet}

{#snippet grid()}
  {#each sections as { title, keys }, index (index)}
    {@const id = title === null ? undefined : `${tabsId}-section-${index}`}
    <section aria-labelledby={id}>
      {#if title !== null}<SectionLabel {id} label={title} />{/if}
      <div class="slots">
        {#each keys as shown, slot (slot)}
          {#if shown}{@render key(shown)}{:else}<span></span>{/if}
        {/each}
      </div>
    </section>
  {/each}
{/snippet}

{#snippet key(shown: RemoteKey, shape: 'key' | 'round' | 'segment' = 'key')}
  <RemoteKeyButton key={shown} {sender} {shape} {onpreview} />
{/snippet}

<style>
  .keypad {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    width: 100%;
    max-width: 440px;
    margin-inline: auto;
    border-radius: var(--radius-card);
  }

  /* Large text takes the room of the second column: the grid is then under the block. */
  @container remote (min-width: 40rem) {
    .keypad.beside {
      display: grid;
      grid-template-columns: minmax(0, 20rem) minmax(0, 1fr);
      align-items: start;
      gap: var(--space-6);
      max-width: none;
    }
  }

  .block,
  .grid {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }

  .stage {
    display: grid;
    gap: var(--space-4);
    min-height: 15rem;
    /* A swipe across changes the page. */
    touch-action: pan-y;
  }

  .stage > .dpad {
    place-self: center;
  }

  .volume,
  .slots {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-2);
  }

  /* Four on every window, so that an empty slot stays where it was left. */
  .slots {
    grid-template-columns: repeat(4, minmax(0, 1fr));
  }

  .keypad:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
  }

  /* For screen readers and keyboard users: the keys the keypad takes. */
  .hint {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }

  /* The ring: four segments around OK, on one round key surface. */
  .dpad {
    display: grid;
    /* minmax(0, …): a caption in a segment wraps in it and leaves the ring round. */
    grid-template:
      '. up .' minmax(0, 1fr)
      'left ok right' minmax(0, 1.3fr)
      '. down .' minmax(0, 1fr)
      / minmax(0, 1fr) minmax(0, 1.3fr) minmax(0, 1fr);
    align-self: center;
    /*
     * The ring takes what the height leaves: a phone shows the whole keypad without scrolling.
     * --dpad-less: the height something above the keypad takes (ActivityStates).
     */
    width: min(100%, 18rem, 34svh - var(--dpad-less, 0px));
    min-width: min(12rem, 100%);
    aspect-ratio: 1;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .dpad > div {
    display: flex;
  }

  .dpad > div > :global(.remote-key) {
    flex: 1;
  }

  .up {
    grid-area: up;
  }

  .down {
    grid-area: down;
  }

  .left {
    grid-area: left;
  }

  .right {
    grid-area: right;
  }

  .ok {
    grid-area: ok;
  }

  .ok > :global(.remote-key) {
    background: var(--key-raised);
    font-size: var(--size-row);
  }

  :global([data-theme='signature-glass']) .dpad {
    background: var(--glass-pad);
  }
  :global([data-theme='signature-glass']) .ok > :global(.remote-key:enabled) {
    position: relative;
    isolation: isolate;
  }

  /* Fade the gradient over the raised key. Pointer capture can clear :active during a hold. */
  :global([data-theme='signature-glass']) .ok > :global(.remote-key:enabled)::before {
    content: '';
    position: absolute;
    inset: 0;
    z-index: -1;
    border-radius: inherit;
    background: var(--glass-ok);
    opacity: var(--ok-highlight, 0);
    transition: opacity var(--dur-short) var(--ease-standard);
  }

  :global([data-theme='signature-glass'])
    .ok
    > :global(.remote-key:enabled:not(.pressed):not(:active)) {
    --ok-highlight: 1;
    color: var(--on-primary);
  }
</style>
