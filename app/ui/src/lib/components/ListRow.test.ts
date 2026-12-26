import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import ListRow from './ListRow.svelte';

const leading = createRawSnippet(() => ({
  render: () => '<span data-testid="leading">icon</span>',
}));

const trailing = createRawSnippet(() => ({
  render: () => '<span>87%</span>',
}));

const trailingButton = createRawSnippet(() => ({
  render: () => '<button type="button" data-testid="row-menu">Menu</button>',
}));

describe('ListRow', () => {
  it('renders a static row with title, subtitle and snippets', () => {
    render(ListRow, {
      props: { title: 'Remotes', subtitle: 'Harmony Elite', leading, trailing, chevron: true },
    });

    expect(screen.getByText('Remotes')).toBeInTheDocument();
    expect(screen.getByText('Harmony Elite')).toBeInTheDocument();
    expect(screen.getByTestId('leading')).toBeInTheDocument();
    expect(screen.getByText('87%')).toBeInTheDocument();
    expect(screen.queryByRole('button')).not.toBeInTheDocument();
  });

  it('is a button when onclick is given', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, { props: { title: 'Network', subtitle: 'Wi-Fi', onclick } });

    const row = screen.getByRole('button', { name: /Network/ });
    await user.click(row);

    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('keeps an interactive trailing control outside the row action', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, {
      props: { title: 'Network', onclick, trailing: trailingButton },
    });

    const row = screen.getByRole('button', { name: /Network/ });
    const menu = screen.getByTestId('row-menu');

    expect(screen.getAllByRole('button')).toHaveLength(2);
    expect(row).not.toContainElement(menu);
    expect(menu).not.toContainElement(row);
    expect(row.closest('li')).toBe(menu.closest('li'));

    await user.click(menu);
    expect(onclick).not.toHaveBeenCalled();
  });

  it('fires from the keyboard when it is a button', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, { props: { title: 'Network', onclick } });

    await user.tab();
    await user.keyboard('{Enter}');

    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('does not fire when a button row is disabled', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, { props: { title: 'Network', disabled: true, onclick } });

    const row = screen.getByRole('button', { name: /Network/ });
    expect(row).toBeDisabled();
    await user.click(row);

    expect(onclick).not.toHaveBeenCalled();
  });

  it('is a link when href is given', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, { props: { title: 'Network', href: '#network', onclick } });

    const row = screen.getByRole('link', { name: /Network/ });
    expect(row).toHaveAttribute('href', '#network');

    await user.click(row);
    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('opens an external link in a new tab, without giving it the app', () => {
    render(ListRow, { props: { title: 'Docs', href: 'https://example.com/', external: true } });

    const row = screen.getByRole('link', { name: /Docs/ });
    expect(row).toHaveAttribute('target', '_blank');
    expect(row).toHaveAttribute('rel', 'noopener noreferrer');
  });

  it('marks a disabled link as disabled and keeps it out of the tab order', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    render(ListRow, {
      props: { title: 'Network', href: '#network', disabled: true, onclick },
    });

    const row = screen.getByRole('link', { name: /Network/ });
    expect(row).toHaveAttribute('aria-disabled', 'true');
    expect(row).toHaveAttribute('tabindex', '-1');

    await user.click(row);
    expect(onclick).not.toHaveBeenCalled();
  });

  it('puts a plain value inside the action, before the chevron', async () => {
    const user = userEvent.setup();
    const onclick = vi.fn();

    const { container } = render(ListRow, {
      props: { title: 'Network', value: 'Connected', chevron: true, onclick },
    });

    const row = screen.getByRole('button', { name: 'Network Connected' });
    const value = screen.getByText('Connected');
    const chevron = container.querySelector('.chevron')!;
    expect(row).toContainElement(value);
    expect(value.compareDocumentPosition(chevron) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();

    await user.click(value);
    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('puts a badge inside the link, so it is part of the row name', () => {
    render(ListRow, { props: { title: 'Network', badge: 'Admin', href: '#/settings/network' } });

    expect(screen.getByRole('link', { name: 'Network Admin' })).toContainElement(
      screen.getByText('Admin'),
    );
  });

  it('follows the badge with more pills, lit or not', () => {
    render(ListRow, {
      props: {
        title: 'Play',
        badge: 'Plugin',
        badges: [{ label: 'Locked' }, { label: 'IR', active: true }],
        onclick: () => {},
      },
    });

    expect(screen.getByRole('button', { name: 'Play Plugin Locked IR' })).toBeInTheDocument();
    expect(screen.getByText('IR')).toHaveClass('active');
    expect(screen.getByText('Locked')).not.toHaveClass('active');
  });

  it('draws the chevron after a trailing snippet', () => {
    const { container } = render(ListRow, {
      props: { title: 'Remotes', trailing, chevron: true },
    });

    const value = screen.getByText('87%');
    const chevron = container.querySelector('.chevron')!;
    expect(container.querySelectorAll('.chevron')).toHaveLength(1);
    expect(value.compareDocumentPosition(chevron) & Node.DOCUMENT_POSITION_FOLLOWING).toBeTruthy();
  });

  it('opens the row from the chevron after a trailing control, for the mouse alone', () => {
    const { container } = render(ListRow, {
      props: { title: 'Remotes', trailing, chevron: true, href: '#/remotes' },
    });

    expect(screen.getAllByRole('link')).toHaveLength(1);
    const open = container.querySelector('.chevron')!.closest('a')!;
    expect(open).toHaveAttribute('href', '#/remotes');
    expect(open).toHaveAttribute('aria-hidden', 'true');
    expect(open).toHaveAttribute('tabindex', '-1');
  });

  it('does not follow a disabled link', () => {
    render(ListRow, { props: { title: 'Network', href: '#network', disabled: true } });

    const event = new MouseEvent('click', { bubbles: true, cancelable: true });
    screen.getByRole('link', { name: /Network/ }).dispatchEvent(event);

    expect(event.defaultPrevented).toBe(true);
  });

  it('gives its trailing control the id of its title', () => {
    const forget = createRawSnippet((titleId: () => string) => ({
      render: () => `<button aria-labelledby="${titleId()}">Forget</button>`,
    }));
    render(ListRow, { props: { title: 'HomeNet', trailing: forget } });
    expect(screen.getByRole('button')).toHaveAccessibleName('HomeNet');
  });
});
