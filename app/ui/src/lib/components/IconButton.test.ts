import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import IconButton from './IconButton.svelte';

const icon = createRawSnippet(() => ({
  render: () => '<svg aria-hidden="true"><path d="M12 5v14" /></svg>',
}));

describe('IconButton', () => {
  it('is a link when it opens another screen', () => {
    render(IconButton, { props: { 'aria-label': 'Edit', icon, href: '#/edit' } });
    const link = screen.getByRole('link', { name: 'Edit' });
    expect(link).toHaveAttribute('href', '#/edit');
    expect(link).not.toHaveAttribute('type');
  });

  it('takes its accessible name from the aria-label prop', () => {
    render(IconButton, { props: { 'aria-label': 'Add device', icon } });

    expect(screen.getByRole('button', { name: 'Add device' })).toBeInTheDocument();
  });

  it('fires onclick', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(IconButton, { props: { 'aria-label': 'Add device', icon, onclick } });
    await user.click(screen.getByRole('button', { name: 'Add device' }));

    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('does not fire when disabled', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(IconButton, {
      props: { 'aria-label': 'Add device', icon, disabled: true, onclick },
    });

    const button = screen.getByRole('button', { name: 'Add device' });
    expect(button).toBeDisabled();
    await user.click(button);

    expect(onclick).not.toHaveBeenCalled();
  });

  it('is reachable with the keyboard', async () => {
    const user = userEvent.setup();

    render(IconButton, { props: { 'aria-label': 'Close', icon } });
    await user.tab();

    expect(screen.getByRole('button', { name: 'Close' })).toHaveFocus();
  });
});
