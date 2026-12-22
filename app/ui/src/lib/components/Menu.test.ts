import { fireEvent, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet, tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import Menu from './Menu.svelte';

const trigger = createRawSnippet(() => ({
  render: () => '<span>More</span>',
}));

const items = [
  { id: 'edit', label: 'Edit activity' },
  { id: 'duplicate', label: 'Duplicate', disabled: true },
  { id: 'delete', label: 'Delete activity' },
];

async function openMenu(onselect = vi.fn()) {
  render(Menu, { label: 'Activity actions', items, onselect, trigger });
  await tick();
  await userEvent.setup().click(screen.getByRole('button', { name: 'More' }));
  return onselect;
}

afterEach(() => {
  document.body.innerHTML = '';
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
});

function rect(overrides: Partial<DOMRect>): DOMRect {
  return {
    x: 0,
    y: 0,
    top: 0,
    left: 0,
    right: 0,
    bottom: 0,
    width: 0,
    height: 0,
    toJSON: () => ({}),
    ...overrides,
  } as DOMRect;
}

function stubSpaceBelow(spaceBelow: number): void {
  vi.spyOn(HTMLElement.prototype, 'getBoundingClientRect').mockImplementation(function (
    this: HTMLElement,
  ) {
    if (this.getAttribute('aria-haspopup') === 'menu') {
      return rect({ top: 652, bottom: 700, height: 48 });
    }
    if (this.getAttribute('role') === 'menu') {
      return rect({ height: 200, width: 180 });
    }
    return rect({});
  });
  vi.stubGlobal('innerHeight', 700 + spaceBelow);
}

describe('Menu', () => {
  it('marks the current one of a choice, reached with the arrow keys like the others', async () => {
    const choices = [
      { id: 'den', label: 'Den', checked: false },
      { id: 'study', label: 'Study', checked: true },
      { id: 'manage', label: 'Manage' },
    ];
    render(Menu, { label: 'Hubs', items: choices, onselect: vi.fn(), trigger });
    await userEvent.click(screen.getByRole('button', { name: 'More' }));

    expect(screen.getByRole('menuitemradio', { name: 'Study' })).toBeChecked();
    expect(screen.getByRole('menuitemradio', { name: 'Den' })).toHaveFocus();
    await userEvent.keyboard('{ArrowUp}');
    expect(screen.getByRole('menuitem', { name: 'Manage' })).toHaveFocus();
  });

  it('opens on ArrowDown at the first enabled item', async () => {
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger });
    await tick();
    const user = userEvent.setup();
    screen.getByRole('button', { name: 'More' }).focus();

    await user.keyboard('{ArrowDown}');

    expect(screen.getByRole('menu')).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();
  });

  it('opens on ArrowUp at the last enabled item', async () => {
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger });
    await tick();
    const user = userEvent.setup();
    screen.getByRole('button', { name: 'More' }).focus();

    await user.keyboard('{ArrowUp}');

    expect(screen.getByRole('menu')).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Delete activity' })).toHaveFocus();
  });

  it('opens on Enter and Space at the first enabled item', async () => {
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger });
    await tick();
    const triggerButton = screen.getByRole('button', { name: 'More' });
    const user = userEvent.setup();
    triggerButton.focus();

    await user.keyboard('{Enter}');
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();

    await user.keyboard('{Escape}');
    triggerButton.focus();
    await user.keyboard(' ');

    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();
  });

  it('opens below when there is room under the trigger', async () => {
    stubSpaceBelow(300);
    await openMenu();

    expect(screen.getByRole('menu')).toHaveAttribute('data-placement', 'below');
  });

  it('flips above when the menu would run off the bottom of the viewport', async () => {
    stubSpaceBelow(20);
    await openMenu();

    expect(screen.getByRole('menu')).toHaveAttribute('data-placement', 'above');
  });

  it('opens from its trigger button and focuses the first item', async () => {
    await openMenu();

    expect(screen.getByRole('button', { name: 'More' })).toHaveAttribute('aria-expanded', 'true');
    expect(screen.getByRole('menu', { name: 'Activity actions' })).toBeInTheDocument();
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();
  });

  it('moves with the arrow keys, Home and End and skips disabled items', async () => {
    await openMenu();
    const user = userEvent.setup();

    await user.keyboard('{ArrowDown}');
    expect(screen.getByRole('menuitem', { name: 'Delete activity' })).toHaveFocus();

    await user.keyboard('{ArrowDown}');
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();

    await user.keyboard('{ArrowUp}');
    expect(screen.getByRole('menuitem', { name: 'Delete activity' })).toHaveFocus();

    await user.keyboard('{Home}');
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();

    await user.keyboard('{End}');
    expect(screen.getByRole('menuitem', { name: 'Delete activity' })).toHaveFocus();
  });

  it('closes on Escape and returns the focus to the trigger', async () => {
    await openMenu();
    const user = userEvent.setup();

    await user.keyboard('{Escape}');

    expect(screen.queryByRole('menu')).toBeNull();
    expect(screen.getByRole('button', { name: 'More' })).toHaveFocus();
  });

  it('closes on pick and reports the item', async () => {
    const onselect = await openMenu();

    await userEvent.setup().click(screen.getByRole('menuitem', { name: 'Delete activity' }));

    expect(onselect).toHaveBeenCalledWith('delete');
    expect(screen.queryByRole('menu')).toBeNull();
    expect(screen.getByRole('button', { name: 'More' })).toHaveFocus();
  });

  it('closes when something outside is pressed', async () => {
    await openMenu();

    await fireEvent.pointerDown(document.body);

    expect(screen.queryByRole('menu')).toBeNull();
  });

  it('does not open an item that is disabled', async () => {
    await openMenu();

    expect(screen.getByRole('menuitem', { name: 'Duplicate' })).toBeDisabled();
  });

  it('names a trigger with visible text by that text, and an empty one by its label', async () => {
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger });
    await tick();
    expect(screen.getByRole('button', { name: 'More' })).not.toHaveAttribute('aria-label');
    document.body.innerHTML = '';

    const iconOnly = createRawSnippet(() => ({ render: () => '<svg aria-hidden="true"></svg>' }));
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger: iconOnly });
    await tick();
    expect(screen.getByRole('button', { name: 'Activity actions' })).toBeInTheDocument();
  });

  it('keeps the items out of the tab order so Tab leaves the menu in one step', async () => {
    vi.useFakeTimers({ shouldAdvanceTime: true });
    render(Menu, { label: 'Activity actions', items, onselect: vi.fn(), trigger });
    const after = document.createElement('button');
    after.textContent = 'After';
    document.body.append(after);
    await tick();
    const user = userEvent.setup({ advanceTimers: vi.advanceTimersByTime });
    await user.click(screen.getByRole('button', { name: 'More' }));
    expect(screen.getByRole('menuitem', { name: 'Edit activity' })).toHaveFocus();

    for (const item of screen.getAllByRole('menuitem')) {
      expect(item).toHaveAttribute('tabindex', '-1');
    }
    await user.tab();
    vi.runAllTimers();
    await tick();

    expect(after).toHaveFocus();
    expect(screen.queryByRole('menu')).not.toBeInTheDocument();
    vi.useRealTimers();
  });
});
