import { MediaQuery } from 'svelte/reactivity';

// Window sizes of docs/UI_DESIGN.md 6.1; not a window as short as a phone on its side.
const EXPANDED_QUERY = '(min-width: 840px) and (min-height: 480px)';

/** Not a phone, nor a tablet held upright. */
const ACTIVITY_BAR_QUERY =
  '(min-width: 600px) and (min-height: 480px) and (orientation: landscape)';

/** A column for the editor's panel beside the remote, which keeps its block and its grid apart. */
const PANEL_QUERY = '(min-width: 1200px) and (min-height: 480px)';

const matching = (query: string): { readonly current: boolean } =>
  typeof window.matchMedia === 'function' ? new MediaQuery(query) : { current: false };

/**
 * Whether the window is Expanded: the grid of keys then stands beside the block. A window without
 * media queries (jsdom) is narrow.
 */
export const expandedWindow = () => matching(EXPANDED_QUERY);

/** Whether the activity bar is over the remote (docs/UI_DESIGN.md 6.2), in place of its header. */
export const activityBarWindow = () => matching(ACTIVITY_BAR_QUERY);

/** Whether the panel of the web remote's editor stands beside the remote; a sheet otherwise. */
export const panelWindow = () => matching(PANEL_QUERY);
