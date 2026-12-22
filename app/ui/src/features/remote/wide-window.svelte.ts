import { MediaQuery } from 'svelte/reactivity';

// Window sizes of docs/UI_DESIGN.md 6.1; not a window as short as a phone on its side.
const MIN_HEIGHT = '(min-height: 480px)';
const WIDE_QUERY = `(min-width: 1100px) and ${MIN_HEIGHT}`;
const EXPANDED_QUERY = `(min-width: 840px) and ${MIN_HEIGHT}`;

/** A window without media queries (jsdom) is a narrow one. */
function matching(query: string): { readonly current: boolean } {
  return typeof window.matchMedia === 'function' ? new MediaQuery(query) : { current: false };
}

/** Whether the remote has room for More keys beside the keypad; else they open in their sheet. */
export const wideWindow = () => matching(WIDE_QUERY);

/** Whether the window is Expanded: the activity bar over the remote then replaces its header. */
export const expandedWindow = () => matching(EXPANDED_QUERY);
