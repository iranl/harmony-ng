/**
 * A small focus trap for modal surfaces (sheets and dialogs).
 *
 * While it is active it keeps the focus inside the container: Tab and Shift+Tab wrap around the
 * focusable elements, and a focus moved outside by any other means is brought back. Releasing it
 * removes the listeners and returns the focus to the element that was focused before.
 */

const FOCUSABLE_SELECTOR = [
  'a[href]',
  'area[href]',
  'audio[controls]',
  'button:not([disabled])',
  'details > summary:first-of-type',
  'iframe',
  'input:not([disabled]):not([type="hidden"])',
  'object',
  'embed',
  'select:not([disabled])',
  'textarea:not([disabled])',
  'video[controls]',
  '[contenteditable]:not([contenteditable="false"])',
  '[tabindex]:not([tabindex="-1"])',
].join(', ');

export interface FocusTrapOptions {
  /** The element to focus when the trap starts. Defaults to the first focusable element. */
  initialFocus?: HTMLElement | null;
  /** The element to focus when the trap is released. Defaults to the element focused before. */
  returnFocus?: HTMLElement | null;
}

export interface FocusTrap {
  /** Stops trapping and returns the focus to the return target when it is still in the document. */
  release: () => void;
}

function isFocusable(element: HTMLElement): boolean {
  if (element.getAttribute('tabindex') === '-1') return false;
  if (element.getAttribute('aria-hidden') === 'true') return false;
  if (element.closest('[hidden], [inert]')) return false;
  return true;
}

/** Every element inside the container that can take the focus, in tab order. */
export function getFocusableElements(container: HTMLElement): HTMLElement[] {
  return Array.from(container.querySelectorAll<HTMLElement>(FOCUSABLE_SELECTOR)).filter(
    isFocusable,
  );
}

/** Starts trapping the focus inside the container. Call `release` to stop and restore it. */
export function trapFocus(container: HTMLElement, options: FocusTrapOptions = {}): FocusTrap {
  const doc = container.ownerDocument;
  const previouslyFocused =
    doc.activeElement instanceof HTMLElement && doc.activeElement !== doc.body
      ? doc.activeElement
      : null;
  const returnTarget = options.returnFocus ?? previouslyFocused;
  const hadTabIndex = container.hasAttribute('tabindex');
  const focusables = getFocusableElements(container);

  if (!hadTabIndex && focusables.length === 0) {
    container.setAttribute('tabindex', '-1');
  }

  let released = false;

  const focusInside = (): void => {
    const [first] = getFocusableElements(container);
    (options.initialFocus ?? first ?? container).focus();
  };

  const onKeyDown = (event: KeyboardEvent): void => {
    if (event.key !== 'Tab') return;

    const items = getFocusableElements(container);
    if (items.length === 0) {
      event.preventDefault();
      container.focus();
      return;
    }

    const first = items[0]!;
    const last = items[items.length - 1]!;
    const active = doc.activeElement;

    if (event.shiftKey) {
      if (active === first || !container.contains(active)) {
        event.preventDefault();
        last.focus();
      }
    } else if (active === last || !container.contains(active)) {
      event.preventDefault();
      first.focus();
    }
  };

  const onFocusIn = (event: FocusEvent): void => {
    if (released) return;
    if (!(event.target instanceof Node) || !container.contains(event.target)) focusInside();
  };

  doc.addEventListener('keydown', onKeyDown, true);
  doc.addEventListener('focusin', onFocusIn, true);
  focusInside();

  return {
    release(): void {
      if (released) return;
      released = true;
      doc.removeEventListener('keydown', onKeyDown, true);
      doc.removeEventListener('focusin', onFocusIn, true);
      if (!hadTabIndex) container.removeAttribute('tabindex');
      if (returnTarget?.isConnected) returnTarget.focus();
    },
  };
}
