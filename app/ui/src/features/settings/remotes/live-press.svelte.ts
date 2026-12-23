import type { ButtonEvent } from '../../../lib/services/types';

/** How long a released key stays lit, so a quick press is still seen. */
export const RELEASE_HOLD_MS = 320;
/** A press whose release never came (the Hub sends none for a held key's repeats) goes dark. */
export const PRESS_TIMEOUT_MS = 10_000;

/** The Bluetooth remote, in place of an RF slot: its keys' events have this `source` and no slot. */
export const BT_REMOTE = 'bt_remote';

/** Whose keys: an RF slot's, or the Bluetooth remote's. */
export type KeySource = number | typeof BT_REMOTE;

/**
 * The key a Hub `button` event (docs/API.md 10.13) names, when it is a physical key of this RF
 * slot or of the Bluetooth remote: the Hub also sends one for `POST /api/button-press` and for a
 * command to an MQTT device (`source` `api`), and those must not light the picture. The name is
 * matched to one of the picture's key ids without regard to case; a name no shown picture draws
 * gives null. So does a held on-screen button, which sends its command's name and `screenButton`
 * (a Hub from before that field sends the name alone, and one that is also a key's lights the key).
 */
export function physicalKey(
  event: ButtonEvent | null | undefined,
  slot: KeySource | undefined,
  ids: Iterable<string>,
): string | null {
  if (!event || event.type !== 'button' || slot === undefined) return null;
  if (
    slot === BT_REMOTE
      ? event.source !== BT_REMOTE
      : event.source !== 'remote_rf' || event.slot !== slot
  ) {
    return null;
  }
  if (event.screenButton !== undefined) return null;
  if (typeof event.button !== 'string' || event.button === '') return null;
  const wanted = event.button.toLowerCase();
  for (const id of ids) if (id.toLowerCase() === wanted) return id;
  return null;
}

/**
 * The physical key of one RF slot, or of the Bluetooth remote, that is down now, from the Hub's
 * button events. `take` is given each new event; it answers the key of a new press.
 */
export class LivePress {
  /** The key lit in the picture. */
  pressed = $state<string | null>(null);

  #seen: ButtonEvent | null;
  #timer: ReturnType<typeof setTimeout> | undefined;

  /** `current` is the Hub's last event when the page opened: a press from before is not shown. */
  constructor(current: ButtonEvent | null = null) {
    this.#seen = current;
  }

  take(
    event: ButtonEvent | null | undefined,
    slot: KeySource | undefined,
    ids: Iterable<string>,
  ): string | null {
    if (!event || event === this.#seen) return null;
    this.#seen = event;
    if (event.action === 'release') {
      // Matched to the lit key alone: the page may show other pictures by now, and an older key's
      // release leaves the lit key and its timer as they are.
      const lit = this.pressed;
      if (lit === null || physicalKey(event, slot, [lit]) === null) return null;
      clearTimeout(this.#timer);
      this.#darken(lit, RELEASE_HOLD_MS);
      return null;
    }
    const key = physicalKey(event, slot, ids);
    if (key === null) return null;
    clearTimeout(this.#timer);
    this.pressed = key;
    // A press waits for its release; any other action (a tap told apart by the Hub) is one blink.
    this.#darken(key, event.action === 'press' ? PRESS_TIMEOUT_MS : RELEASE_HOLD_MS);
    return key;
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
