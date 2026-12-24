import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import Button from './Button.svelte';

const text = (value: string) => createRawSnippet(() => ({ render: () => value }));

describe('Button', () => {
  it('renders its label and fires onclick', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(Button, { props: { children: text('Save activity'), onclick } });

    const button = screen.getByRole('button', { name: 'Save activity' });
    await user.click(button);

    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('exposes the chosen variant and size', () => {
    render(Button, {
      props: { children: text('Turn off'), variant: 'power', size: 'large' },
    });

    const button = screen.getByRole('button', { name: 'Turn off' });
    expect(button).toHaveAttribute('data-variant', 'power');
    expect(button).toHaveAttribute('data-size', 'large');
  });

  it('draws a link with the button look when given an address', () => {
    render(Button, {
      props: {
        children: text('Manage Hubs'),
        href: '#/settings/hubs',
        variant: 'tonal',
        'aria-describedby': 'hint',
      },
    });

    const link = screen.getByRole('link', { name: 'Manage Hubs' });
    expect(link).toHaveAttribute('href', '#/settings/hubs');
    expect(link).toHaveClass('button');
    expect(link).toHaveAttribute('data-variant', 'tonal');
    expect(link).toHaveAttribute('aria-describedby', 'hint');
    expect(screen.queryByRole('button')).not.toBeInTheDocument();
  });

  it('keeps its name when disabled and does not fire', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(Button, { props: { children: text('Delete'), disabled: true, onclick } });

    const button = screen.getByRole('button', { name: 'Delete' });
    expect(button).toBeDisabled();
    await user.click(button);

    expect(onclick).not.toHaveBeenCalled();
  });

  it('stays focusable while loading but ignores clicks', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(Button, { props: { children: text('Saving'), loading: true, onclick } });

    const button = screen.getByRole('button', { name: 'Saving' });
    expect(button).toHaveAttribute('aria-busy', 'true');
    expect(button).toHaveAttribute('aria-disabled', 'true');
    expect(button).not.toBeDisabled();

    await user.click(button);
    expect(onclick).not.toHaveBeenCalled();
  });

  it('keeps focus when it starts loading after a click', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    const { rerender } = render(Button, {
      props: { children: text('Save'), loading: false, onclick },
    });

    const button = screen.getByRole('button', { name: 'Save' });
    await user.click(button);
    expect(button).toHaveFocus();

    await rerender({ loading: true });

    expect(screen.getByRole('button', { name: 'Save' })).toHaveFocus();
    expect(button).toHaveAttribute('aria-busy', 'true');
    expect(button).toHaveAttribute('aria-disabled', 'true');
  });

  it('is reachable with the keyboard', async () => {
    const user = userEvent.setup();

    render(Button, { props: { children: text('Next') } });

    await user.tab();

    expect(screen.getByRole('button', { name: 'Next' })).toHaveFocus();
  });

  it.each([
    ['button', undefined],
    ['link', '#/devices'],
  ])('as a %s, reads what it acts on after its label', (role, href) => {
    document.body.insertAdjacentHTML('beforeend', '<span id="row">HomeNet</span>');
    render(Button, { props: { children: text('Forget'), context: 'row', href } });
    expect(screen.getByRole(role)).toHaveAccessibleName('Forget HomeNet');
    document.getElementById('row')?.remove();
  });
});
