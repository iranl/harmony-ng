import { tick } from 'svelte';

/**
 * Gives the focus back to a button whose row moved when `rows` changed: the browser drops it, and
 * the button pressed again must move the same row. Call it while the component initialises.
 */
export function keepFocusOnMove(rows: () => unknown): void {
  $effect.pre(() => {
    void rows();
    const focused = document.activeElement;
    void tick().then(() => {
      if (document.activeElement === document.body && focused instanceof HTMLElement)
        focused.focus();
    });
  });
}
