import { fireEvent, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import Dialog from './Dialog.svelte';

afterEach(() => {
  document.body.innerHTML = '';
});

describe('Dialog', () => {
  it('renders nothing while closed', () => {
    render(Dialog, {
      open: false,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });

    expect(screen.queryByRole('dialog')).toBeNull();
  });

  it('shows the question, the consequence and both choices', async () => {
    render(Dialog, {
      open: true,
      title: 'Delete TV?',
      message: 'Used by 2 activities.',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });
    await tick();

    expect(screen.getByRole('dialog', { name: 'Delete TV?' })).toHaveAttribute(
      'aria-modal',
      'true',
    );
    expect(screen.getByText('Used by 2 activities.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Cancel' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Delete' })).toBeInTheDocument();
  });

  it('gives the initial focus to the safe choice', async () => {
    render(Dialog, {
      open: true,
      title: 'Delete TV?',
      destructive: true,
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });
    await tick();

    expect(screen.getByRole('button', { name: 'Cancel' })).toHaveFocus();
  });

  it('calls cancel on Escape without confirming', async () => {
    const onconfirm = vi.fn();
    const oncancel = vi.fn();
    render(Dialog, {
      open: true,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm,
      oncancel,
    });
    await tick();

    await userEvent.setup().keyboard('{Escape}');

    expect(oncancel).toHaveBeenCalledTimes(1);
    expect(onconfirm).not.toHaveBeenCalled();
  });

  it('takes Escape on an alert as its acknowledgement, through cancel', async () => {
    const onconfirm = vi.fn();
    const oncancel = vi.fn();
    render(Dialog, {
      open: true,
      variant: 'alert',
      title: 'Hub updated',
      confirmLabel: 'OK',
      onconfirm,
      oncancel,
    });
    await tick();

    await userEvent.setup().keyboard('{Escape}');

    expect(oncancel).toHaveBeenCalledTimes(1);
    expect(onconfirm).not.toHaveBeenCalled();
  });

  it('picks the confirm or cancel action when clicked', async () => {
    const onconfirm = vi.fn();
    const oncancel = vi.fn();
    render(Dialog, {
      open: true,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm,
      oncancel,
    });
    await tick();

    const user = userEvent.setup();
    await user.click(screen.getByRole('button', { name: 'Delete' }));
    await user.click(screen.getByRole('button', { name: 'Cancel' }));

    expect(onconfirm).toHaveBeenCalledTimes(1);
    expect(oncancel).toHaveBeenCalledTimes(1);
  });

  it('keeps the confirm button off while confirmDisabled is set', async () => {
    const onconfirm = vi.fn();
    render(Dialog, {
      open: true,
      title: 'Type RESET',
      confirmLabel: 'Revert',
      cancelLabel: 'Cancel',
      confirmDisabled: true,
      onconfirm,
      oncancel: vi.fn(),
    });
    await tick();

    await userEvent.setup().click(screen.getByRole('button', { name: 'Revert' }));
    expect(screen.getByRole('button', { name: 'Revert' })).toBeDisabled();
    expect(onconfirm).not.toHaveBeenCalled();
  });

  it('treats a destructive question as an alert dialog', async () => {
    render(Dialog, {
      open: true,
      title: 'Delete TV?',
      destructive: true,
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });
    await tick();

    expect(screen.getByRole('alertdialog', { name: 'Delete TV?' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Delete' })).toHaveAttribute('data-variant', 'power');
  });

  it('shows a single acknowledgement button for an alert', async () => {
    render(Dialog, {
      open: true,
      variant: 'alert',
      title: 'Update failed',
      message: 'The Hub did not answer.',
      confirmLabel: 'OK',
      oncancel: vi.fn(),
      onconfirm: vi.fn(),
    });
    await tick();

    expect(screen.getByRole('button', { name: 'OK' })).toHaveFocus();
    expect(screen.queryByRole('button', { name: 'Cancel' })).toBeNull();
  });

  it('returns the focus to the trigger on close', async () => {
    const trigger = document.createElement('button');
    trigger.type = 'button';
    trigger.textContent = 'Delete TV';
    document.body.append(trigger);
    trigger.focus();

    const { rerender } = render(Dialog, {
      open: true,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });
    await tick();

    await rerender({ open: false });

    expect(trigger).toHaveFocus();
  });

  it('does not cancel when the area outside the panel is clicked', async () => {
    const oncancel = vi.fn();
    const { container } = render(Dialog, {
      open: true,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel,
    });
    await tick();

    await fireEvent.click(container.querySelector('[aria-hidden="true"]')!);

    expect(oncancel).not.toHaveBeenCalled();
  });

  it('locks the page scroll while open and restores it on close', async () => {
    const { rerender } = render(Dialog, {
      open: true,
      title: 'Delete TV?',
      confirmLabel: 'Delete',
      cancelLabel: 'Cancel',
      onconfirm: vi.fn(),
      oncancel: vi.fn(),
    });
    await tick();

    expect(document.body.style.overflow).toBe('hidden');

    await rerender({ open: false });

    expect(document.body.style.overflow).toBe('');
  });
});
