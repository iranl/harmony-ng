import type { ButtonEvent } from '../../../lib/services/types';

/** How long a released key stays lit, so a quick press is still seen (the Mac Companion's 320 ms). */
export const RELEASE_HOLD_MS = 320;
/** A press whose release never came (the Hub sends none for a held key's repeats) goes dark. */
export const PRESS_TIMEOUT_MS = 10_000;

/**
 * The key a Hub `button` event (docs/API.md 10.13) names, when it is a physical key of this RF
 * slot: the Hub also sends one for every command a client or an activity sends (`source` `api`),
 * and those must not light the picture. The name is matched to one of the picture's key ids
 * without regard to case; a key the picture does not draw keeps the Hub's name.
 */
export function physicalKey(
  event: ButtonEvent | null | undefined,
  slot: number | undefined,
  ids: Iterable<string> = [],
): string | null {
  if (!event || event.type !== 'button' || slot === undefined) return null;
  if (event.source !== 'remote_rf' || event.slot !== slot) return null;
  if (typeof event.button !== 'string' || event.button === '') return null;
  const wanted = event.button.toLowerCase();
  for (const id of ids) if (id.toLowerCase() === wanted) return id;
  return event.button;
}

/**
 * The physical key of one RF slot that is down now, and the last one pressed, from the Hub's
 * button events. `take` is given each new event; it answers the key of a new press.
 */
export class LivePress {
  /** The key lit in the picture. */
  pressed = $state<string | null>(null);
  /** The last key pressed on the remote, kept after its release. */
  last = $state<string | null>(null);

  #seen: ButtonEvent | null;
  #timer: ReturnType<typeof setTimeout> | undefined;

  /** `current` is the Hub's last event when the page opened: a press from before is not shown. */
  constructor(current: ButtonEvent | null = null) {
    this.#seen = current;
  }

  take(
    event: ButtonEvent | null | undefined,
    slot: number | undefined,
    ids: Iterable<string> = [],
  ): string | null {
    if (!event || event === this.#seen) return null;
    this.#seen = event;
    const key = physicalKey(event, slot, ids);
    if (key === null) return null;
    if (event.action === 'release') {
      // An older key's release leaves the lit key and its timer as they are.
      if (this.pressed !== key) return null;
      clearTimeout(this.#timer);
      this.#darken(key, RELEASE_HOLD_MS);
      return null;
    }
    clearTimeout(this.#timer);
    this.pressed = key;
    this.last = key;
    // A press waits for its release; any other action (a tap told apart by the Hub) is one blink.
    this.#darken(key, event.action === 'press' ? PRESS_TIMEOUT_MS : RELEASE_HOLD_MS);
    return key;
  }

  /** Forgets the keys, as when the page turns to another slot. */
  reset(): void {
    clearTimeout(this.#timer);
    this.pressed = null;
    this.last = null;
  }

  dispose(): void {
    clearTimeout(this.#timer);
  }

  #darken(key: string, after: number): void {
    this.#timer = setTimeout(() => {
      if (this.pressed === key) this.pressed = null;
    }, after);
  }
}
