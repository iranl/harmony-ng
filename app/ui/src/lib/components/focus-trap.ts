/**
 * A small focus trap for modal surfaces (sheets and dialogs).
 *
 * While it is active it keeps the focus inside the container: the browser moves the focus within
 * it (so a radio group stays one tab stop and a focused menu item tabs on in page order), and the
 * trap takes over only at the ends, where Tab and Shift+Tab wrap around. A focus moved outside by
 * any other means is brought back. Releasing it removes the listeners and returns the focus to
 * the element that was focused before.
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
  /**
   * Where the focus goes when this trap is released, in order of preference: its own return
   * target, then those of traps below it that were released while this one was on top.
   */
  returnTargets: (HTMLElement | SVGElement)[];
  /** Set when the entry left the stack by pruning: whether it was the top one then. */
  prunedAsTop?: boolean;
}

const stack: StackEntry[] = [];

/** Removes the entry at `index`, passing its return targets to the trap above it, if any. */
function removeEntry(index: number): void {
  const [entry] = stack.splice(index, 1);
  const above = stack[index];
  if (entry && above) above.returnTargets.push(...entry.returnTargets);
}

/** Drops traps whose container left the document without being released. */
function pruneStack(): void {
  for (let index = stack.length - 1; index >= 0; index -= 1) {
    const entry = stack[index]!;
    if (entry.container.isConnected) continue;
    entry.prunedAsTop = index === stack.length - 1;
    removeEntry(index);
  }
}

function isRadio(element: Element | null): element is HTMLInputElement {
  return element instanceof HTMLInputElement && element.type === 'radio' && element.name !== '';
}

/** The radios that form one tab stop with `radio`. */
function radioGroup(radio: HTMLInputElement): HTMLInputElement[] {
  const scope = radio.form ?? radio.ownerDocument;
  return Array.from(scope.querySelectorAll<HTMLInputElement>('input[type="radio"]')).filter(
    (other) => other.name === radio.name && (other.form ?? other.ownerDocument) === scope,
  );
}

function inSameRadioGroup(a: Element | null, b: Element): boolean {
  return isRadio(a) && isRadio(b) && a !== b && radioGroup(a).includes(b);
}

/** The element the browser would focus for `element`: the checked radio of a group. */
function tabStop(element: HTMLElement): HTMLElement {
  if (!isRadio(element)) return element;
  return radioGroup(element).find((radio) => radio.checked) ?? element;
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
  '[tabindex]',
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
  // A negative tabindex takes an element out of the tab order, and the browser reads one it cannot
  // parse as -1 on an element that is not focusable by itself. Only with the attribute: a
  // contenteditable element reads -1 without one and is still a stop.
  if (element.hasAttribute('tabindex') && element.tabIndex < 0) return false;
  // Covers a control inside a disabled fieldset, which its own `disabled` does not show.
  if (element.matches(':disabled')) return false;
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
  const focused = doc.activeElement;
  // A key of the drawn remotes is an SVG element.
  const focusable = focused instanceof HTMLElement || focused instanceof SVGElement;
  const previouslyFocused = focusable && focused !== doc.body ? focused : null;
  const returnTarget = options.returnFocus ?? previouslyFocused;
  const hadTabIndex = container.hasAttribute('tabindex');
  const focusables = getFocusableElements(container);

  if (!hadTabIndex && focusables.length === 0) {
    container.setAttribute('tabindex', '-1');
  }

  let released = false;
  const entry: StackEntry = {
    container,
    returnTargets: returnTarget ? [returnTarget] : [],
  };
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
    // The chosen element may have left since the trap started (a "Cancel loading" button).
    const initial = options.initialFocus;
    if (initial?.isConnected && container.contains(initial) && isFocusable(initial)) {
      initial.focus();
      return;
    }
    const [first] = getFocusableElements(container);
    (first ?? container).focus();
  };

  const onKeyDown = (event: KeyboardEvent): void => {
    if (event.key !== 'Tab' || !isTop()) return;

    const inner = getFocusableElements(container);
    const regions = companions();
    const outer = regions.flatMap((companion) => getFocusableElements(companion));
    if (inner.length === 0 && outer.length === 0) {
      event.preventDefault();
      container.focus();
      return;
    }

    const active = doc.activeElement instanceof HTMLElement ? doc.activeElement : null;
    const backward = event.shiftKey;
    let own: HTMLElement[];
    let other: HTMLElement[];
    if (active && container.contains(active)) {
      [own, other] = [inner, outer];
    } else if (active && regions.some((companion) => companion.contains(active))) {
      [own, other] = [outer, inner];
    } else {
      // The focus is outside the trap: bring it to the matching end.
      const all = [...inner, ...outer];
      event.preventDefault();
      tabStop((backward ? all.at(-1) : all[0])!).focus();
      return;
    }

    // While a tab stop is left in this direction, the browser moves the focus in its own order.
    const ahead = own.some((item) => {
      if (item === active || inSameRadioGroup(active, item)) return false;
      const position = active!.compareDocumentPosition(item);
      // A focusable ancestor of the focus precedes it: Shift+Tab goes there, as in the browser.
      return (
        (position &
          (backward ? Node.DOCUMENT_POSITION_PRECEDING : Node.DOCUMENT_POSITION_FOLLOWING)) !==
        0
      );
    });
    if (ahead) return;

    // At an end: go on to the other region (container and companions), or wrap around.
    event.preventDefault();
    const next = backward ? (other.at(-1) ?? own.at(-1)) : (other[0] ?? own[0]);
    if (next) tabStop(next).focus();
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
      // Decided by the stack alone: a trap whose container left under a newer one is not the top
      // one, and hands its return targets to the trap above it instead of moving the focus.
      const index = stack.indexOf(entry);
      const wasTop = index === -1 ? entry.prunedAsTop === true : index === stack.length - 1;
      if (index !== -1) removeEntry(index);
      pruneStack();
      doc.removeEventListener('keydown', onKeyDown, true);
      doc.removeEventListener('focusin', onFocusIn, true);
      if (!hadTabIndex) container.removeAttribute('tabindex');
      // A trap released under a newer one leaves the focus where the newer trap keeps it.
      if (!wasTop) return;
      const below = stack.at(-1);
      const connected = entry.returnTargets.filter((target) => target.isConnected);
      const target = below
        ? connected.find((candidate) => below.container.contains(candidate))
        : connected[0];
      if (target) {
        target.focus();
      } else if (below) {
        const [first] = getFocusableElements(below.container);
        (first ?? below.container).focus();
      }
    },
  };
}
