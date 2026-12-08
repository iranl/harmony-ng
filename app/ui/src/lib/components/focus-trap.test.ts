import { afterEach, describe, expect, it } from 'vitest';
import { FOCUS_TRAP_COMPANION, getFocusableElements, trapFocus } from './focus-trap';

function press(key: string, init: KeyboardEventInit = {}): void {
  document.dispatchEvent(
    new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true, ...init }),
  );
}

function createContainer(markup: string): HTMLDivElement {
  const container = document.createElement('div');
  container.innerHTML = markup;
  document.body.append(container);
  return container;
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('getFocusableElements', () => {
  it('lists the tabbable elements in order and skips disabled or hidden ones', () => {
    const container = createContainer(`
      <button type="button">First</button>
      <button type="button" disabled>Disabled</button>
      <input type="hidden" />
      <a href="#somewhere">Link</a>
      <span tabindex="-1">Skipped</span>
      <div hidden><button type="button">Hidden</button></div>
      <textarea></textarea>
    `);

    const labels = getFocusableElements(container).map((element) => element.tagName.toLowerCase());

    expect(labels).toEqual(['button', 'a', 'textarea']);
  });
});

describe('trapFocus', () => {
  it('focuses the first focusable element when it starts', () => {
    const container = createContainer(
      '<button type="button">First</button><button>Second</button>',
    );

    trapFocus(container);

    expect(document.activeElement).toBe(container.querySelector('button'));
  });

  it('can focus a chosen element instead', () => {
    const container = createContainer(
      '<button type="button">First</button><button>Second</button>',
    );
    const second = container.querySelectorAll('button')[1]!;

    trapFocus(container, { initialFocus: second });

    expect(document.activeElement).toBe(second);
  });

  it('wraps Tab from the last element to the first and Shift+Tab back', () => {
    const container = createContainer(
      '<button type="button">First</button><button>Second</button>',
    );
    const [first, second] = Array.from(container.querySelectorAll('button'));

    trapFocus(container);
    expect(document.activeElement).toBe(first);

    second!.focus();
    press('Tab');
    expect(document.activeElement).toBe(first);

    press('Tab', { shiftKey: true });
    expect(document.activeElement).toBe(second);
  });

  it('brings the focus back when it is moved outside the container', () => {
    const outside = document.createElement('button');
    outside.type = 'button';
    outside.textContent = 'Outside';
    document.body.append(outside);
    const container = createContainer('<button type="button">First</button>');

    trapFocus(container);
    outside.focus();

    expect(document.activeElement).toBe(container.querySelector('button'));
  });

  it('focuses the container itself when it holds nothing focusable', () => {
    const container = createContainer('<p>Read only</p>');

    const trap = trapFocus(container);
    expect(document.activeElement).toBe(container);

    trap.release();
    expect(container.hasAttribute('tabindex')).toBe(false);
  });

  it('returns the focus to the previously focused element on release', () => {
    const trigger = document.createElement('button');
    trigger.type = 'button';
    trigger.textContent = 'Open';
    document.body.append(trigger);
    trigger.focus();

    const container = createContainer('<button type="button">First</button>');
    const trap = trapFocus(container);
    expect(document.activeElement).toBe(container.querySelector('button'));

    trap.release();
    expect(document.activeElement).toBe(trigger);
  });

  it('stops trapping once released', () => {
    const container = createContainer('<button type="button">First</button>');
    const trap = trapFocus(container);

    trap.release();
    const outside = document.createElement('button');
    outside.type = 'button';
    document.body.append(outside);
    outside.focus();

    expect(document.activeElement).toBe(outside);
  });

  it('skips elements that are not rendered', () => {
    const container = createContainer(
      '<button type="button">Visible</button><button type="button" style="display: none">Gone</button>',
    );
    const trap = trapFocus(container);
    const [visible] = container.querySelectorAll('button');

    expect(getFocusableElements(container)).toEqual([visible]);
    press('Tab');
    expect(document.activeElement).toBe(visible);
    trap.release();
  });

  it('lets only the newest trap act, and hands back to the one below on release', () => {
    const lower = createContainer('<button type="button">Lower</button>');
    const lowerTrap = trapFocus(lower);
    const lowerButton = lower.querySelector('button')!;
    expect(document.activeElement).toBe(lowerButton);

    const upper = createContainer(
      '<button type="button">A</button><button type="button">B</button>',
    );
    const upperTrap = trapFocus(upper);
    const [a, b] = upper.querySelectorAll('button');
    expect(document.activeElement).toBe(a);

    press('Tab');
    expect(document.activeElement).toBe(b);
    press('Tab');
    expect(document.activeElement).toBe(a);

    upperTrap.release();
    expect(document.activeElement).toBe(lowerButton);
    lowerTrap.release();
  });

  it('lets the focus into a companion region and tabs through it', () => {
    const companion = document.createElement('div');
    companion.setAttribute(FOCUS_TRAP_COMPANION, '');
    companion.innerHTML = '<button type="button">Retry</button>';
    document.body.append(companion);
    const container = createContainer('<button type="button">Only</button>');
    const trap = trapFocus(container);
    const only = container.querySelector('button')!;
    const retry = companion.querySelector('button')!;

    press('Tab');
    expect(document.activeElement).toBe(retry);
    press('Tab');
    expect(document.activeElement).toBe(only);
    retry.focus();
    expect(document.activeElement).toBe(retry);
    trap.release();
  });
});
