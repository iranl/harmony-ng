import { getContext, setContext, type Snippet } from 'svelte';
import type { StatusTone } from './StatusDot.svelte';

/**
 * A status the screen titles show under them, unless a screen has its own subtitle: a link to
 * where it is managed.
 */
export interface ScreenStatus {
  label: string;
  tone: StatusTone;
  href: string;
  onback?: () => void;
  /** Drawn in place of the link: a menu that shows the same status. */
  menu?: Snippet;
}

const SCREEN_STATUS_CONTEXT = Symbol('screen-status');

/** Called by the app shell: `read` gives the status, or null to show none. */
export function setScreenStatus(read: () => ScreenStatus | null): void {
  setContext(SCREEN_STATUS_CONTEXT, read);
}

/** The status set above the calling component; none outside the shell (tests, the gallery). */
export function getScreenStatus(): () => ScreenStatus | null {
  return getContext<(() => ScreenStatus | null) | undefined>(SCREEN_STATUS_CONTEXT) ?? (() => null);
}
