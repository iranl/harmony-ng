import { getContext, setContext, type Snippet } from 'svelte';
import type { TopBarAction } from '../../lib/components/TopBar.svelte';

/** What a sub-page puts in the shell's top bar (docs/UI_DESIGN.md 6.2). */
export interface TopBarContent {
  /** Replaces the route's title: the device's name rather than "Device". */
  readonly title?: string;
  /** At most two (docs/UI_DESIGN.md 6.2); more go in the menu. */
  readonly actions?: readonly TopBarAction[];
  readonly menu?: Snippet;
}

/** The shell's top bar, filled by the screen on show. */
export class TopBarSlot {
  content = $state.raw<TopBarContent | null>(null);
}

const TOP_BAR_CONTEXT = Symbol('top-bar');

/** Called by the app shell, which draws {@link TopBarSlot.content} in its top bar. */
export function setTopBarContext(slot: TopBarSlot): void {
  setContext(TOP_BAR_CONTEXT, slot);
}

/**
 * Fills the shell's top bar while the calling screen lives, following what `content` reads.
 * Call it while the screen initialises. Throws when no shell provided a top bar.
 */
export function useTopBar(content: () => TopBarContent): void {
  const slot = getContext<TopBarSlot | undefined>(TOP_BAR_CONTEXT);
  if (slot === undefined) throw new Error('useTopBar() needs the app shell above it.');
  $effect(() => {
    const value = content();
    slot.content = value;
    // The next screen may have filled the bar already: only this screen's content goes.
    return () => {
      if (slot.content === value) slot.content = null;
    };
  });
}
