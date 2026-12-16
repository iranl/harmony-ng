import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import TopBar, { type TopBarAction } from './TopBar.svelte';

const icon = createRawSnippet(() => ({ render: () => '<svg></svg>' }));
const menu = createRawSnippet(() => ({
  render: () => '<button type="button" aria-label="More actions">More</button>',
}));

describe('TopBar', () => {
  it('shows the title and a named back button', () => {
    render(TopBar, { title: 'Device', backLabel: 'Back', onback: () => {} });

    expect(screen.getByRole('heading', { name: 'Device' })).toBeTruthy();
    expect(screen.getByRole('button', { name: 'Back' })).toBeTruthy();
  });

  it('calls back on a click', async () => {
    const onback = vi.fn();
    render(TopBar, { title: 'Device', backLabel: 'Back', onback });

    await userEvent.click(screen.getByRole('button', { name: 'Back' }));
    expect(onback).toHaveBeenCalledTimes(1);
  });

  it('keeps back off while asked to wait', async () => {
    const onback = vi.fn();
    render(TopBar, { title: 'Device', backLabel: 'Back', onback, backDisabled: true });

    const back = screen.getByRole('button', { name: 'Back' });
    expect(back).toBeDisabled();
    await userEvent.click(back);
    expect(onback).not.toHaveBeenCalled();
  });

  it('calls back from the keyboard', async () => {
    const onback = vi.fn();
    render(TopBar, { title: 'Device', backLabel: 'Back', onback });

    const back = screen.getByRole('button', { name: 'Back' });
    back.focus();
    await userEvent.keyboard('{Enter}');
    expect(onback).toHaveBeenCalledTimes(1);
  });

  it('renders up to two actions and their labels', async () => {
    const power = vi.fn();
    const edit = vi.fn();
    const actions: readonly TopBarAction[] = [
      { id: 'power', label: 'Power', icon, onclick: power },
      { id: 'edit', label: 'Edit', icon, onclick: edit },
    ];
    render(TopBar, { title: 'Device', backLabel: 'Back', onback: () => {}, actions });

    await userEvent.click(screen.getByRole('button', { name: 'Power' }));
    await userEvent.click(screen.getByRole('button', { name: 'Edit' }));

    expect(power).toHaveBeenCalledTimes(1);
    expect(edit).toHaveBeenCalledTimes(1);
  });

  it('does not fire a disabled action', async () => {
    const edit = vi.fn();
    const actions: readonly TopBarAction[] = [
      { id: 'edit', label: 'Edit', icon, onclick: edit, disabled: true },
    ];
    render(TopBar, { title: 'Device', backLabel: 'Back', onback: () => {}, actions });

    const button = screen.getByRole('button', { name: 'Edit' });
    expect(button).toBeDisabled();

    await userEvent.click(button);
    expect(edit).not.toHaveBeenCalled();
  });

  it('renders the menu snippet', () => {
    render(TopBar, { title: 'Device', backLabel: 'Back', onback: () => {}, menu });

    expect(screen.getByRole('button', { name: 'More actions' })).toBeInTheDocument();
  });
});
