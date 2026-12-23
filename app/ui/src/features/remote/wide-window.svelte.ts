import { MediaQuery } from 'svelte/reactivity';

// Window sizes of docs/UI_DESIGN.md 6.1; not a window as short as a phone on its side.
const EXPANDED_QUERY = '(min-width: 840px) and (min-height: 480px)';

/**
 * Whether the window is Expanded: the activity bar over the remote then replaces its header, and
 * the grid of keys stands beside the block. A window without media queries (jsdom) is narrow.
 */
export const expandedWindow = (): { readonly current: boolean } =>
  typeof window.matchMedia === 'function' ? new MediaQuery(EXPANDED_QUERY) : { current: false };
