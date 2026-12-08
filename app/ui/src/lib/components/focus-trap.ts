/**
 * A small focus trap for modal surfaces (sheets and dialogs).
 *
 * While it is active it keeps the focus inside the container: Tab and Shift+Tab wrap around the
 * focusable elements, and a focus moved outside by any other means is brought back. Releasing it
 * removes the listeners and returns the focus to the element that was focused before.
 *
 * Traps stack: only the newest one acts, so a dialog opened beside an open sheet owns the focus
 * until it is released, and the sheet's trap takes over again after that.
 *
 * Elements marked with {@link FOCUS_TRAP_COMPANION} (the snackbar region) stay reachable from
 * every trap: Tab goes through their controls after the container's, and focus there is kept.
 */

/** Marks a region whose controls every active trap lets the focus into. */
export const FOCUS_TRAP_COMPANION = 'data-focus-trap-companion';

interface StackEntry {
  container: HTMLElement;
}

const stack: StackEntry[] = [];

/** Drops traps whose container left the document without being released. */
function pruneStack(): void {
  for (let index = stack.length - 1; index >= 0; index -= 1) {
    if (!stack[index]!.container.isConnected) stack.splice(index, 1);
  }
}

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

function isRendered(element: HTMLElement): boolean {
  if (typeof element.checkVisibility === 'function') {
    return element.checkVisibility({ visibilityProperty: true });
  }
  // jsdom and older engines: no layout, so fall back to the computed styles up the tree.
  const view = element.ownerDocument.defaultView;
  for (let node: HTMLElement | null = element; node; node = node.parentElement) {
    const style = view?.getComputedStyle(node);
    if (style?.display === 'none') return false;
    if (node === element && style?.visibility === 'hidden') return false;
  }
  return true;
}

function isFocusable(element: HTMLElement): boolean {
  if (element.getAttribute('tabindex') === '-1') return false;
  if (element.getAttribute('aria-hidden') === 'true') return false;
  if (element.closest('[hidden], [inert]')) return false;
  return isRendered(element);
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
  const entry: StackEntry = { container };
  const isTop = (): boolean => {
    pruneStack();
    return stack.at(-1) === entry;
  };

  const companions = (): HTMLElement[] =>
    Array.from(doc.querySelectorAll<HTMLElement>(`[${FOCUS_TRAP_COMPANION}]`)).filter(
      (companion) => !container.contains(companion),
    );

  const isKept = (target: Node): boolean =>
    container.contains(target) || companions().some((companion) => companion.contains(target));

  const focusInside = (): void => {
    const [first] = getFocusableElements(container);
    (options.initialFocus ?? first ?? container).focus();
  };

  const onKeyDown = (event: KeyboardEvent): void => {
    if (event.key !== 'Tab' || !isTop()) return;

    const items = [
      ...getFocusableElements(container),
      ...companions().flatMap((companion) => getFocusableElements(companion)),
    ];
    if (items.length === 0) {
      event.preventDefault();
      container.focus();
      return;
    }

    const first = items[0]!;
    const last = items[items.length - 1]!;
    const active = doc.activeElement;

    const index = active instanceof HTMLElement ? items.indexOf(active) : -1;

    // The browser's own order would leave the container for the companions' place in the page;
    // move through the combined list instead and wrap at both ends.
    event.preventDefault();
    if (event.shiftKey) {
      (index <= 0 ? last : items[index - 1]!).focus();
    } else {
      (index === -1 || active === last ? first : items[index + 1]!).focus();
    }
  };

  const onFocusIn = (event: FocusEvent): void => {
    if (released || !isTop()) return;
    if (!(event.target instanceof Node) || !isKept(event.target)) focusInside();
  };

  stack.push(entry);
  doc.addEventListener('keydown', onKeyDown, true);
  doc.addEventListener('focusin', onFocusIn, true);
  focusInside();

  return {
    release(): void {
      if (released) return;
      released = true;
      const wasTop = !container.isConnected || isTop();
      const index = stack.indexOf(entry);
      if (index !== -1) stack.splice(index, 1);
      pruneStack();
      doc.removeEventListener('keydown', onKeyDown, true);
      doc.removeEventListener('focusin', onFocusIn, true);
      if (!hadTabIndex) container.removeAttribute('tabindex');
      // A trap released under a newer one leaves the focus where the newer trap keeps it.
      if (!wasTop) return;
      const below = stack.at(-1);
      if (returnTarget?.isConnected && (!below || below.container.contains(returnTarget))) {
        returnTarget.focus();
      } else if (below) {
        const [first] = getFocusableElements(below.container);
        (first ?? below.container).focus();
      } else if (returnTarget?.isConnected) {
        returnTarget.focus();
      }
    },
  };
}
