<script lang="ts">
  import backIcon from '@phosphor-icons/core/assets/regular/arrow-u-up-left.svg?raw';
  import downIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
  import leftIcon from '@phosphor-icons/core/assets/regular/caret-left.svg?raw';
  import rightIcon from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
  import upIcon from '@phosphor-icons/core/assets/regular/caret-up.svg?raw';
  import moreIcon from '@phosphor-icons/core/assets/regular/dots-three.svg?raw';
  import forwardIcon from '@phosphor-icons/core/assets/regular/fast-forward.svg?raw';
  import homeIcon from '@phosphor-icons/core/assets/regular/house.svg?raw';
  import menuIcon from '@phosphor-icons/core/assets/regular/list.svg?raw';
  import minusIcon from '@phosphor-icons/core/assets/regular/minus.svg?raw';
  import pauseIcon from '@phosphor-icons/core/assets/regular/pause.svg?raw';
  import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
  import plusIcon from '@phosphor-icons/core/assets/regular/plus.svg?raw';
  import rewindIcon from '@phosphor-icons/core/assets/regular/rewind.svg?raw';
  import muteIcon from '@phosphor-icons/core/assets/regular/speaker-slash.svg?raw';
  import exitIcon from '@phosphor-icons/core/assets/regular/x.svg?raw';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import Icon from '../../lib/components/Icon.svelte';
  import { t } from '../../lib/i18n/index.svelte';
  import { phosphorPaths } from '../../lib/icons/phosphor';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import { KeyPress } from './key-press';
  import { roleKey, type KeyBindings, type KeyRole, type RemoteKey } from './keys';
  import RemoteKeyButton from './RemoteKey.svelte';

  /**
   * The keypad of docs/UI_DESIGN.md 7.3: the transport row, the D-pad ring with OK, the VOL and
   * CH rockers, and Back, Home (or Menu), Exit and Mute between them. Every key shows, inactive
   * when the remote's devices have no command for it.
   */
  interface Props {
    split?: boolean;
    bindings: KeyBindings;
    sender: Pick<CommandSender, 'send'>;
    /** Opens More keys; left out where they show beside the keypad. */
    onmore?: () => void;
    onpreview?: (text: string | null) => void;
  }

  let { bindings, sender, onmore, onpreview, split = false }: Props = $props();
  const TAP_SLOP = 12;
  const SWIPE_DISTANCE = 65;
  const SWIPE_AXIS_RATIO = 1.5;
  const tabsId = $props.id();
  const panelId = tabsId + '-panel';
  let page = $state<'navigation' | 'playback'>('navigation');
  let touchStart: Touch | null = null;
  let swipeKey: Element | null = null;
  function changePage(next: string): void {
    if (next !== 'navigation' && next !== 'playback') return;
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
      changePage(dx < 0 ? 'playback' : 'navigation');
  }

  const hintId = tabsId + '-hint';
  const key = (role: KeyRole): RemoteKey => roleKey(role, bindings);
  // Home when the devices have one, else Menu; More keys has the other.
  const homeRole = $derived<KeyRole>(bindings.home || !bindings.menu ? 'home' : 'menu');

  const icons = {
    up: phosphorPaths(upIcon),
    down: phosphorPaths(downIcon),
    left: phosphorPaths(leftIcon),
    right: phosphorPaths(rightIcon),
    rewind: phosphorPaths(rewindIcon),
    play: phosphorPaths(playIcon),
    pause: phosphorPaths(pauseIcon),
    forward: phosphorPaths(forwardIcon),
    more: phosphorPaths(moreIcon),
    back: phosphorPaths(backIcon),
    home: phosphorPaths(homeIcon),
    menu: phosphorPaths(menuIcon),
    exit: phosphorPaths(exitIcon),
    mute: phosphorPaths(muteIcon),
    plus: phosphorPaths(plusIcon),
    minus: phosphorPaths(minusIcon),
  };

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
    const { binding, label, repeats } = key(role);
    if (!binding && (role === 'pageUp' || role === 'pageDown')) return;
    event.preventDefault();
    // The keyboard's own repeat: the key is still down, and the press repeats it already.
    if (event.repeat || held[event.key]) return;
    if (!binding) return;
    const press = new KeyPress(
      (action) => sender.send(binding.device, binding.command, { action, label }),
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
  role="group"
  aria-label={t('remote.keypad')}
  aria-describedby={hintId}
  tabindex="0"
  onkeydown={keydown}
  onkeyup={keyup}
  onfocusout={focusout}
>
  <p id={hintId} class="hint">{t('remote.keypad_hint')}</p>

  {#if split}
    <SegmentedTabs
      id={tabsId}
      label={t('remote.control_page')}
      segments={[
        { id: 'navigation', label: t('remote.navigation_page') },
        { id: 'playback', label: t('remote.playback_page') },
      ]}
      selected={page}
      onselect={changePage}
      panelId={() => panelId}
    />
    <div
      class="split-stage"
      id={panelId}
      role="tabpanel"
      tabindex="-1"
      aria-labelledby={segmentTabId(tabsId, page)}
      ontouchstart={swipeStart}
      ontouchmove={swipe}
      ontouchend={swipe}
      ontouchcancel={swipe}
    >
      {#if page === 'navigation'}
        {@render dpad()}
        {#if bindings.pageUp || bindings.pageDown}
          <div class="page-keys">
            <RemoteKeyButton key={key('pageUp')} {sender} {onpreview} /><RemoteKeyButton
              key={key('pageDown')}
              {sender}
              {onpreview}
            />
          </div>
        {/if}
      {:else}
        <div class="playback-grid">
          {@render iconKey('rewind', icons.rewind)}
          {@render iconKey('play', icons.play)}
          {@render iconKey('fastForward', icons.forward)}
          {@render iconKey('pause', icons.pause)}
          <RemoteKeyButton key={key('replay')} {sender} {onpreview} />
          <RemoteKeyButton key={key('skip')} {sender} {onpreview} />
          {@render rocker('channelUp', 'channelDown', t('remote.channel_overline'))}
        </div>
      {/if}
    </div>
    <div class="fixed-volume" role="group" aria-label={t('remote.volume_overline')}>
      {@render iconKey('volumeDown', icons.minus)}
      {@render iconKey('mute', icons.mute)}
      {@render iconKey('volumeUp', icons.plus)}
    </div>
    <div class="fixed-shortcuts">
      {@render iconKey(homeRole, homeRole === 'home' ? icons.home : icons.menu)}
      {@render iconKey('back', icons.back)}
      {@render iconKey('exit', icons.exit)}
      {@render more()}
    </div>
  {:else}
    <div class="transport">
      {@render iconKey('rewind', icons.rewind)}
      {@render iconKey('play', icons.play)}
      {@render iconKey('pause', icons.pause)}
      {@render iconKey('fastForward', icons.forward)}
      {@render more()}
    </div>
    {@render dpad()}
    <div class="lower">
      {@render rocker('volumeUp', 'volumeDown', t('remote.volume_overline'))}
      <div class="middle">
        {@render iconKey('back', icons.back)}
        {@render iconKey(homeRole, homeRole === 'home' ? icons.home : icons.menu)}
        {@render iconKey('exit', icons.exit)}
        {@render iconKey('mute', icons.mute)}
      </div>
      {@render rocker('channelUp', 'channelDown', t('remote.channel_overline'))}
    </div>
  {/if}
</div>

{#snippet more()}
  {#if onmore}
    <button type="button" class="more" aria-haspopup="dialog" onclick={onmore}>
      <Icon paths={icons.more} />
      <span>{t('remote.more_keys')}</span>
    </button>
  {/if}
{/snippet}

{#snippet dpad()}
  <div class="dpad">
    <div class="up">{@render iconKey('up', icons.up, 'segment')}</div>
    <div class="left">{@render iconKey('left', icons.left, 'segment')}</div>
    <div class="ok">
      <RemoteKeyButton key={key('select')} {sender} shape="round" {onpreview} />
    </div>
    <div class="right">{@render iconKey('right', icons.right, 'segment')}</div>
    <div class="down">{@render iconKey('down', icons.down, 'segment')}</div>
  </div>
{/snippet}

<!-- A key shows its role's icon unless a saved layout gave it a caption of its own (it sends
     another command, or the admin named it): then that caption, whatever the UI language. -->
{#snippet iconKey(role: KeyRole, paths: readonly string[], shape: 'key' | 'segment' = 'key')}
  {@const shown = key(role)}
  {#if shown.binding?.label === undefined}
    <RemoteKeyButton key={shown} {sender} {shape} {onpreview}>
      <Icon {paths} />
    </RemoteKeyButton>
  {:else}
    <RemoteKeyButton key={shown} {sender} {shape} {onpreview} />
  {/if}
{/snippet}

<!-- A rocker: two keys in one pill, with its name between them. -->
{#snippet rocker(upRole: KeyRole, downRole: KeyRole, overline: string)}
  <div class="rocker">
    {@render iconKey(upRole, icons.plus, 'segment')}
    <span class="overline" aria-hidden="true">{overline}</span>
    {@render iconKey(downRole, icons.minus, 'segment')}
  </div>
{/snippet}

<style>
  .page-keys,
  .fixed-volume,
  .fixed-shortcuts {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: var(--space-2);
  }
  .split-stage {
    min-height: 15rem;
    display: grid;
    place-items: center;
    gap: var(--space-2);
    touch-action: pan-y;
  }
  .page-keys,
  .playback-grid {
    width: 100%;
  }
  .playback-grid {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-2);
  }
  .fixed-volume {
    grid-template-columns: repeat(3, minmax(0, 1fr));
  }
  .playback-grid > .rocker {
    grid-column: 1 / -1;
    width: 4rem;
    justify-self: center;
  }
  .fixed-shortcuts {
    grid-template-columns: none;
    grid-auto-flow: column;
    grid-auto-columns: minmax(0, 1fr);
  }

  .keypad {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    width: 100%;
    max-width: 440px;
    margin-inline: auto;
    border-radius: var(--radius-card);
    /* The column it gets, against the text size: see the query at the end. */
    container-type: inline-size;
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

  .transport {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(var(--key-min), 1fr));
    gap: var(--space-2);
  }

  .more {
    display: inline-flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 2px;
    min-height: var(--key-min);
    padding: var(--space-1);
    border: 0;
    border-radius: var(--radius-key);
    background: var(--primary-container);
    color: var(--on-primary-container);
    font: inherit;
    font-size: var(--size-caption);
    font-weight: 500;
    cursor: pointer;
  }

  .more:focus-visible {
    outline: none;
    box-shadow: var(--focus-ring);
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

  .lower {
    display: grid;
    grid-template-columns: 4rem 1fr 4rem;
    gap: var(--space-3);
  }

  .rocker {
    display: grid;
    grid-template-rows: 1fr auto 1fr;
    overflow: hidden;
    border-radius: var(--radius-full);
    background: var(--key);
  }

  .rocker > :global(.remote-key) {
    min-height: var(--key-min);
  }

  .overline {
    color: var(--text-variant);
    font-size: var(--size-overline);
    font-weight: 600;
    letter-spacing: 1px;
    text-align: center;
    text-transform: uppercase;
  }

  .middle {
    display: grid;
    grid-template-columns: repeat(2, 1fr);
    gap: var(--space-2);
  }

  /*
   * Large text (a column narrower than 16 times the text size, where the lower row and a longer
   * More keys label stop fitting: a 360 px phone's 328 px column past about 128 %, a 320 px
   * phone's 288 px past 112 %): More keys takes a row of its own, the rockers share one above the
   * keys between them, the split layout's shortcuts go two a row, and a label breaks between its
   * words before it breaks inside one.
   */
  @container (max-width: 16rem) {
    .more {
      grid-column: 1 / -1;
      overflow-wrap: break-word;
    }

    .lower,
    .fixed-shortcuts {
      grid-template-columns: repeat(2, minmax(0, 1fr));
    }

    .fixed-shortcuts {
      grid-auto-flow: row;
    }

    .middle {
      grid-row: 2;
      grid-column: 1 / -1;
    }

    /* Keyboard focus as the screen reads: VOL, CH, then the keys between them. */
    .lower {
      reading-flow: grid-rows;
    }

    .overline {
      overflow-wrap: break-word;
    }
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
