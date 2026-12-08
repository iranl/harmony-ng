import { fireEvent, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet, tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import Sheet from './Sheet.svelte';
import SheetWithDialog from '../../test/harness/SheetWithDialog.svelte';

const body = createRawSnippet(() => ({
  render: () => '<p>Sheet body</p>',
}));

afterEach(() => {
  document.body.innerHTML = '';
});

describe('Sheet', () => {
  it('renders nothing while closed', () => {
    render(Sheet, { open: false, title: 'Filters', closeLabel: 'Close', onclose: vi.fn() });

    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('exposes a modal dialog named by its title', async () => {
    render(Sheet, {
      open: true,
      title: 'Filters',
      closeLabel: 'Close',
      onclose: vi.fn(),
      children: body,
    });
    await tick();

    const dialog = screen.getByRole('dialog', { name: 'Filters' });
    expect(dialog).toHaveAttribute('aria-modal', 'true');
    expect(screen.getByText('Sheet body')).toBeInTheDocument();
  });

  it('closes on Escape', async () => {
    const onclose = vi.fn();
    render(Sheet, { open: true, title: 'Filters', closeLabel: 'Close', onclose });
    await tick();

    await userEvent.setup().keyboard('{Escape}');

    expect(onclose).toHaveBeenCalledTimes(1);
  });

  it('closes when the scrim is clicked', async () => {
    const onclose = vi.fn();
    const { container } = render(Sheet, {
      open: true,
      title: 'Filters',
      closeLabel: 'Close',
      onclose,
    });
    await tick();

    await fireEvent.click(container.querySelector('button[aria-hidden="true"]')!);

    expect(onclose).toHaveBeenCalledTimes(1);
  });

  it('moves the focus inside and returns it to the trigger on close', async () => {
    const trigger = document.createElement('button');
    trigger.type = 'button';
    trigger.textContent = 'Open filters';
    document.body.append(trigger);
    trigger.focus();

    const { rerender } = render(Sheet, {
      open: true,
      title: 'Filters',
      closeLabel: 'Close',
      onclose: vi.fn(),
    });
    await tick();

    // With no content of its own to focus, the sheet starts on its close button.
    expect(screen.getByRole('button', { name: 'Close' })).toHaveFocus();

    await rerender({ open: false });

    expect(trigger).toHaveFocus();
  });

  it('keeps Tab inside the sheet content', async () => {
    const content = createRawSnippet(() => ({
      render: () =>
        '<div><button type="button">First</button><button type="button">Last</button></div>',
    }));
    render(Sheet, {
      open: true,
      title: 'Filters',
      closeLabel: 'Close',
      onclose: vi.fn(),
      children: content,
    });
    await tick();

    const first = screen.getByRole('button', { name: 'First' });
    const last = screen.getByRole('button', { name: 'Last' });

    expect(first).toHaveFocus();
    last.focus();
    const user = userEvent.setup();
    await user.tab();
    expect(screen.getByRole('button', { name: 'Close' })).toHaveFocus();
    await user.tab();
    expect(first).toHaveFocus();
  });

  it('locks the page scroll while open and restores it on close', async () => {
    const { rerender } = render(Sheet, {
      open: true,
      title: 'Filters',
      closeLabel: 'Close',
      onclose: vi.fn(),
    });
    await tick();

    expect(document.body.style.overflow).toBe('hidden');

    await rerender({ open: false });

    expect(document.body.style.overflow).toBe('');
  });

  it('has a named close button for users without Escape or a scrim tap', async () => {
    const onclose = vi.fn();
    render(Sheet, { open: true, title: 'Filters', closeLabel: 'Close', onclose, children: body });
    await tick();

    await userEvent.setup().click(screen.getByRole('button', { name: 'Close' }));

    expect(onclose).toHaveBeenCalledTimes(1);
  });

  it('gives the focus to a dialog opened beside it, and back after', async () => {
    const user = userEvent.setup();
    const onclosesheet = vi.fn();
    const oncanceldialog = vi.fn();
    render(SheetWithDialog, { onclosesheet, oncanceldialog });
    await tick();

    const deleteButton = screen.getByRole('button', { name: 'Delete device' });
    expect(deleteButton).toHaveFocus();
    await user.click(deleteButton);
    await tick();

    const cancel = screen.getByRole('button', { name: 'Cancel' });
    expect(cancel).toHaveFocus();

    await user.tab();
    expect(screen.getByRole('button', { name: 'Delete' })).toHaveFocus();
    await user.tab();
    expect(cancel).toHaveFocus();
    await user.tab({ shift: true });
    expect(screen.getByRole('button', { name: 'Delete' })).toHaveFocus();

    await user.keyboard('{Escape}');
    await tick();

    expect(oncanceldialog).toHaveBeenCalledTimes(1);
    expect(onclosesheet).not.toHaveBeenCalled();
    expect(screen.queryByRole('alertdialog')).toBeNull();
    expect(screen.getByRole('dialog', { name: 'Device' })).toBeInTheDocument();
    expect(deleteButton).toHaveFocus();
  });
});
