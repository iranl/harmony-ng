import { MediaQuery } from 'svelte/reactivity';

// Window sizes of docs/UI_DESIGN.md 6.1; not a window as short as a phone on its side.
const EXPANDED_QUERY = '(min-width: 840px) and (min-height: 480px)';

/** A column for the editor's panel beside the remote, which keeps its block and its grid apart. */
const PANEL_QUERY = '(min-width: 1200px) and (min-height: 480px)';

const matching = (query: string): { readonly current: boolean } =>
  typeof window.matchMedia === 'function' ? new MediaQuery(query) : { current: false };

/**
 * Whether the window is Expanded: the activity bar over the remote then replaces its header, and
 * the grid of keys stands beside the block. A window without media queries (jsdom) is narrow.
 */
export const expandedWindow = () => matching(EXPANDED_QUERY);

/** Whether the panel of the web remote's editor stands beside the remote; a sheet otherwise. */
export const panelWindow = () => matching(PANEL_QUERY);

/**
 * Whether the rows of Activities and Devices have room for all their buttons: an Expanded window,
 * but not a tablet held upright.
 */
export const rowActionsWindow = () => matching(`${EXPANDED_QUERY} and (orientation: landscape)`);
