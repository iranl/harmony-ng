/**
 * Body scroll lock shared by every overlay.
 *
 * Locks are reference counted: a dialog opened over a sheet keeps the lock until both are closed.
 * While locked, the body stops scrolling and a padding equal to the scrollbar width keeps the
 * page from jumping sideways when the scrollbar disappears. The previous inline styles are put
 * back when the last lock is released.
 */

let lockCount = 0;
let savedOverflow = '';
let savedPaddingRight = '';

/** Locks the page behind overlays; call the returned function when the overlay closes. */
export function lockScroll(): () => void {
  if (lockCount === 0) {
    const body = document.body;
    savedOverflow = body.style.overflow;
    savedPaddingRight = body.style.paddingRight;

    const scrollbarGap = Math.max(0, window.innerWidth - document.documentElement.clientWidth);
    body.style.overflow = 'hidden';

    if (scrollbarGap > 0) {
      const padding = Number.parseFloat(getComputedStyle(body).paddingRight) || 0;
      body.style.paddingRight = `${padding + scrollbarGap}px`;
    }
  }

  lockCount += 1;
  let released = false;

  return () => {
    if (released) return;
    released = true;
    lockCount = Math.max(0, lockCount - 1);
    if (lockCount > 0) return;

    const body = document.body;
    body.style.overflow = savedOverflow;
    body.style.paddingRight = savedPaddingRight;
  };
}
