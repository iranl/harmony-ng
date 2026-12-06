import { afterEach, describe, expect, it } from 'vitest';
import { getFocusableElements, trapFocus } from './focus-trap';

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
});
