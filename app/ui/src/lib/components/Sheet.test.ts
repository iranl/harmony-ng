import { fireEvent, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet, tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import Sheet from './Sheet.svelte';

const body = createRawSnippet(() => ({
  render: () => '<p>Sheet body</p>',
}));

afterEach(() => {
  document.body.innerHTML = '';
});

describe('Sheet', () => {
  it('renders nothing while closed', () => {
    render(Sheet, { open: false, title: 'Filters', onclose: vi.fn() });

    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('exposes a modal dialog named by its title', async () => {
    render(Sheet, { open: true, title: 'Filters', onclose: vi.fn(), children: body });
    await tick();

    const dialog = screen.getByRole('dialog', { name: 'Filters' });
    expect(dialog).toHaveAttribute('aria-modal', 'true');
    expect(screen.getByText('Sheet body')).toBeInTheDocument();
  });

  it('closes on Escape', async () => {
    const onclose = vi.fn();
    render(Sheet, { open: true, title: 'Filters', onclose });
    await tick();

    await userEvent.setup().keyboard('{Escape}');

    expect(onclose).toHaveBeenCalledTimes(1);
  });

  it('closes when the scrim is clicked', async () => {
    const onclose = vi.fn();
    const { container } = render(Sheet, { open: true, title: 'Filters', onclose });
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

    const { rerender } = render(Sheet, { open: true, title: 'Filters', onclose: vi.fn() });
    await tick();

    expect(screen.getByRole('dialog', { name: 'Filters' })).toHaveFocus();

    await rerender({ open: false });

    expect(trigger).toHaveFocus();
  });

  it('keeps Tab inside the sheet content', async () => {
    const content = createRawSnippet(() => ({
      render: () =>
        '<div><button type="button">First</button><button type="button">Last</button></div>',
    }));
    render(Sheet, { open: true, title: 'Filters', onclose: vi.fn(), children: content });
    await tick();

    const first = screen.getByRole('button', { name: 'First' });
    const last = screen.getByRole('button', { name: 'Last' });

    last.focus();
    await userEvent.setup().tab();
    expect(first).toHaveFocus();
  });

  it('locks the page scroll while open and restores it on close', async () => {
    const { rerender } = render(Sheet, { open: true, title: 'Filters', onclose: vi.fn() });
    await tick();

    expect(document.body.style.overflow).toBe('hidden');

    await rerender({ open: false });

    expect(document.body.style.overflow).toBe('');
  });
});
