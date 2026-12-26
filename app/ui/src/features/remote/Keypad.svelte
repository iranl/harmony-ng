<script lang="ts">
  import type { Snippet } from 'svelte';
  import SegmentedTabs from '../../lib/components/SegmentedTabs.svelte';
  import { segmentTabId } from '../../lib/components/segmented-tabs';
  import { t } from '../../lib/i18n/index.svelte';
  import type { CommandSender } from '../devices/command-sender.svelte';
  import BelowKeys from './BelowKeys.svelte';
  import Dpad from './Dpad.svelte';
  import { KeyPress } from './key-press';
  import type { KeyShape } from './KeyFace.svelte';
  import KeyGrid from './KeyGrid.svelte';
  import type { KeyRole, RemoteKey } from './keys';
  import RemoteFrame from './RemoteFrame.svelte';
  import RemoteKeyButton from './RemoteKey.svelte';
  import VolumeKeys from './VolumeKeys.svelte';
  import { usableKeys, usableSections, type WebRemote } from './web-layout';

  /**
   * The keys of a remote (docs/UI_DESIGN.md 7.3): the block, which is the volume row over the
   * D-pad ring with OK and shows every key, inactive when nothing answers it, with three keys below;
   * then the grid, sections of four keys a row.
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
  const below = $derived(usableKeys(remote.below));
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
        sender.send(binding.device, binding.command, {
          action,
          label,
          value: binding.value,
          by: binding.by,
        }),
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

  {#if paged && remote.block}
    <div class="paged" class:wide>
      <VolumeKeys block={remote.block} {key} />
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
        {#if page === 'block'}{@render arrows()}{:else}{@render grid()}{/if}
      </div>
      {@render status()}
      {@render actions()}
    </div>
  {:else}
    <RemoteFrame {wide} block={remote.block ? block : undefined}>
      {#if !remote.block}{@render status()}{/if}
      {@render grid()}
      {@render actions()}
    </RemoteFrame>
  {/if}
</div>

{#snippet block()}
  {#if remote.block}
    <VolumeKeys block={remote.block} {key} />
    {@render arrows()}
    {@render status()}
  {/if}
{/snippet}

{#snippet arrows()}
  {#if remote.block}<Dpad block={remote.block} {key} />{/if}
  {#if below.some(Boolean)}<BelowKeys keys={below} {key} />{/if}
{/snippet}

{#snippet grid()}
  <KeyGrid {sections} {key} />
{/snippet}

{#snippet key(shown: RemoteKey, shape: KeyShape | undefined)}
  <RemoteKeyButton key={shown} {sender} {shape} {onpreview} />
{/snippet}

<style>
  .keypad {
    border-radius: var(--radius-card);
  }

  .paged {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    max-width: 440px;
    margin-inline: auto;
  }

  /* Its left edge is the page's, as with the standard layout. */
  .paged.wide {
    margin-inline-start: 0;
  }

  .stage {
    display: grid;
    gap: var(--space-4);
    min-height: 15rem;
    /* A swipe across changes the page. */
    touch-action: pan-y;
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
</style>
