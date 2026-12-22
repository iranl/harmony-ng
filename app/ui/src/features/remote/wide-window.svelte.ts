import { MediaQuery } from 'svelte/reactivity';

/** From 1100 px wide (and a window not as short as a phone on its side), docs/UI_DESIGN.md 6.1. */
const WIDE_QUERY = '(min-width: 1100px) and (min-height: 480px)';

/**
 * Whether the remote has room for More keys beside the keypad. A window without media queries
 * (jsdom) is a narrow one: More keys then open in their sheet.
 */
export function wideWindow(): { readonly current: boolean } {
  return typeof window.matchMedia === 'function' ? new MediaQuery(WIDE_QUERY) : { current: false };
}
