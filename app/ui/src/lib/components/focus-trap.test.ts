import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it } from 'vitest';
import { screen } from '@testing-library/svelte';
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

  it('skips controls in a disabled fieldset, any negative tabindex and one the browser ignores', () => {
    const container = createContainer(`
      <button type="button">Kept</button>
      <fieldset disabled><button type="button">In fieldset</button></fieldset>
      <button type="button" tabindex="-2">Negative</button>
      <div tabindex="x">Unparsable</div>
      <div tabindex="">Empty</div>
      <div contenteditable="true">Editable</div>
      <button type="button" tabindex="x">Odd</button>
    `);

    // A button is focusable by itself: the browser ignores the value and keeps it a stop.
    expect(getFocusableElements(container).map((element) => element.textContent)).toEqual([
      'Kept',
      'Editable',
      'Odd',
    ]);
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

  it('gives the focus back to a drawn key, an SVG element', () => {
    const outside = createContainer('<svg><g role="button" tabindex="0"></g></svg>');
    const key = outside.querySelector('g')!;
    key.focus();
    const trap = trapFocus(createContainer('<button type="button">Inside</button>'));
    expect(key).not.toHaveFocus();
    trap.release();
    expect(key).toHaveFocus();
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

  it('lets only the newest trap act, and hands back to the one below on release', async () => {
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

    const user = userEvent.setup();
    await user.tab();
    expect(document.activeElement).toBe(b);
    await user.tab();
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

  it('lets the browser tab on from a focused menu item inside the trap', async () => {
    const user = userEvent.setup();
    const container = createContainer(`
      <button type="button">Before menu</button>
      <div role="menu"><button type="button" role="menuitem" tabindex="-1">Rename</button></div>
      <button type="button">After menu</button>
      <button type="button">Close</button>
    `);
    const trap = trapFocus(container);
    const item = screen.getByRole('menuitem', { name: 'Rename' });

    item.focus();
    await user.tab();
    expect(document.activeElement).toBe(screen.getByRole('button', { name: 'After menu' }));

    item.focus();
    await user.tab({ shift: true });
    expect(document.activeElement).toBe(screen.getByRole('button', { name: 'Before menu' }));
    trap.release();
  });

  it('keeps a radio group one tab stop on its checked radio', async () => {
    const user = userEvent.setup();
    const container = createContainer(`
      <button type="button">Close</button>
      <input type="radio" name="theme" value="system" aria-label="System" />
      <input type="radio" name="theme" value="light" aria-label="Light" checked />
      <input type="radio" name="theme" value="dark" aria-label="Dark" />
      <button type="button">Save</button>
    `);
    const trap = trapFocus(container);
    const close = screen.getByRole('button', { name: 'Close' });
    const light = screen.getByRole('radio', { name: 'Light' });
    const save = screen.getByRole('button', { name: 'Save' });

    await user.tab();
    expect(document.activeElement).toBe(light);
    await user.tab();
    expect(document.activeElement).toBe(save);
    await user.tab();
    expect(document.activeElement).toBe(close);
    await user.tab({ shift: true });
    expect(document.activeElement).toBe(save);
    await user.tab({ shift: true });
    expect(document.activeElement).toBe(light);
    trap.release();
  });

  it('wraps from a radio group that ends the container to its first control', async () => {
    const user = userEvent.setup();
    const container = createContainer(`
      <button type="button">Close</button>
      <input type="radio" name="theme" value="light" aria-label="Light" checked />
      <input type="radio" name="theme" value="dark" aria-label="Dark" />
    `);
    const trap = trapFocus(container);
    const light = screen.getByRole('radio', { name: 'Light' });

    light.focus();
    await user.tab();
    expect(document.activeElement).toBe(screen.getByRole('button', { name: 'Close' }));
    await user.tab({ shift: true });
    expect(document.activeElement).toBe(light);
    trap.release();
  });

  it('falls back to the first control when the initial focus target is gone', () => {
    const container = createContainer(
      '<button type="button">Cancel loading</button><button type="button">Save</button>',
    );
    const [cancel, save] = container.querySelectorAll('button');
    const trap = trapFocus(container, { initialFocus: cancel });
    expect(document.activeElement).toBe(cancel);

    cancel!.remove();
    const outside = createContainer('<button type="button">Outside</button>').querySelector(
      'button',
    )!;
    outside.focus();

    expect(document.activeElement).toBe(save);
    trap.release();
  });

  it.each([
    ['a disabled fieldset', '<fieldset disabled><button type="button">Off</button></fieldset>'],
    ['a negative tabindex', '<button type="button" tabindex="-2">Off</button>'],
  ])('wraps past a control in %s', (_, markup) => {
    const container = createContainer(
      `<button type="button">Close</button><button type="button">Before</button>${markup}`,
    );
    const trap = trapFocus(container);
    const [close, before] = container.querySelectorAll('button');

    press('Tab', { shiftKey: true });
    expect(document.activeElement).toBe(before);
    press('Tab');
    expect(document.activeElement).toBe(close);
    trap.release();
  });

  it('lets Shift+Tab reach a focusable ancestor of the focus, as the browser does', () => {
    const container = createContainer(`
      <div tabindex="0" role="listbox" aria-label="Devices"><button type="button">Inner</button></div>
      <button type="button">Close</button>
    `);
    const trap = trapFocus(container);
    container.querySelector<HTMLButtonElement>('[role="listbox"] button')!.focus();

    const event = new KeyboardEvent('keydown', {
      key: 'Tab',
      shiftKey: true,
      bubbles: true,
      cancelable: true,
    });
    document.dispatchEvent(event);

    // The trap leaves the move to the browser, which focuses the listbox.
    expect(event.defaultPrevented).toBe(false);
    trap.release();
  });

  it('lets Tab reach a descendant of the focus, as the browser does', () => {
    const container = createContainer(`
      <button type="button">Close</button>
      <div tabindex="0" role="listbox" aria-label="Devices"><button type="button">Inner</button></div>
    `);
    const trap = trapFocus(container);
    container.querySelector<HTMLElement>('[role="listbox"]')!.focus();

    const event = new KeyboardEvent('keydown', { key: 'Tab', bubbles: true, cancelable: true });
    document.dispatchEvent(event);

    // The listbox's own button is the next stop: the browser moves there.
    expect(event.defaultPrevented).toBe(false);
    trap.release();
  });

  it('brings the focus from outside to the checked radio of a group at either end', () => {
    const container = createContainer(`
      <input type="radio" name="first" aria-label="A" />
      <input type="radio" name="first" aria-label="B" checked />
      <button type="button">Middle</button>
      <input type="radio" name="last" aria-label="C" checked />
      <input type="radio" name="last" aria-label="D" />
    `);
    const trap = trapFocus(container);
    const [, b, c] = container.querySelectorAll('input');

    (document.activeElement as HTMLElement).blur();
    press('Tab');
    expect(document.activeElement).toBe(b);

    (document.activeElement as HTMLElement).blur();
    press('Tab', { shiftKey: true });
    expect(document.activeElement).toBe(c);
    trap.release();
  });

  it.each([
    ['sheet first', true],
    ['dialog first', false],
  ])(
    'returns to the opener when one action closes both overlays (%s released)',
    (_, sheetFirst) => {
      const opener = createContainer('<button type="button">Edit device</button>').querySelector(
        'button',
      )!;
      opener.focus();
      const sheet = createContainer('<button type="button">Delete device</button>');
      const sheetTrap = trapFocus(sheet);
      const dialog = createContainer('<button type="button">Delete</button>');
      const dialogTrap = trapFocus(dialog);

      // Both leave the document before either trap is released.
      sheet.remove();
      dialog.remove();
      const traps = sheetFirst ? [sheetTrap, dialogTrap] : [dialogTrap, sheetTrap];
      traps.forEach((trap) => trap.release());

      expect(document.activeElement).toBe(opener);
    },
  );

  it('prefers a return target inside the trap below over one outside it', () => {
    const base = createContainer('<button type="button">Open sheet</button>');
    const baseTrap = trapFocus(base);
    const openSheet = base.querySelector('button')!;
    const companion = createContainer('<button type="button">Undo</button>');
    companion.setAttribute(FOCUS_TRAP_COMPANION, '');
    const undo = companion.querySelector('button')!;

    const sheet = createContainer('<button type="button">Close</button>');
    const sheetTrap = trapFocus(sheet, { returnFocus: openSheet });
    undo.focus();
    const dialog = createContainer('<button type="button">OK</button>');
    const dialogTrap = trapFocus(dialog);

    // The sheet closes under the dialog and hands its target on: the dialog now holds Undo
    // (outside the base trap) first, then Open sheet.
    sheet.remove();
    sheetTrap.release();
    dialogTrap.release();

    expect(document.activeElement).toBe(openSheet);
    baseTrap.release();
  });

  it('returns the focus to the opener of a lower trap that closes under the upper one', () => {
    const opener = createContainer('<button type="button">Edit device</button>').querySelector(
      'button',
    )!;
    opener.focus();
    const sheet = createContainer('<button type="button">Delete device</button>');
    const sheetTrap = trapFocus(sheet);
    const dialog = createContainer(
      '<button type="button">Cancel</button><button type="button">Delete</button>',
    );
    const dialogTrap = trapFocus(dialog);
    const [, confirm] = dialog.querySelectorAll('button');
    confirm!.focus();

    sheet.remove();
    sheetTrap.release();
    expect(document.activeElement).toBe(confirm);

    dialog.remove();
    dialogTrap.release();
    expect(document.activeElement).toBe(opener);
  });
});
