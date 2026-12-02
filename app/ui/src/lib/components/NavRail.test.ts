import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it } from 'vitest';
import NavRail, { type NavigationItem } from './NavRail.svelte';

const icon = createRawSnippet(() => ({ render: () => '<svg></svg>' }));
const mark = createRawSnippet(() => ({ render: () => '<svg data-testid="mark"></svg>' }));

const items: readonly NavigationItem[] = [
  { id: 'remote', label: 'Remote', href: '#/remote', icon },
  { id: 'activities', label: 'Activities', href: '#/activities', icon },
  { id: 'devices', label: 'Devices', href: '#/devices', icon },
  { id: 'settings', label: 'Settings', href: '#/settings', icon },
];

describe('NavRail', () => {
  it('renders the four tabs in a named navigation', () => {
    render(NavRail, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    expect(screen.getByRole('navigation', { name: 'Primary' })).toBeTruthy();
    expect(screen.getAllByRole('link')).toHaveLength(4);
    expect(screen.getByRole('link', { name: 'Settings' })).toHaveAttribute('href', '#/settings');
  });

  it('marks the selected tab as the current page', () => {
    render(NavRail, { items, selectedId: 'activities', ariaLabel: 'Primary' });

    expect(screen.getByRole('link', { name: 'Activities' })).toHaveAttribute(
      'aria-current',
      'page',
    );
    expect(screen.getByRole('link', { name: 'Remote' })).not.toHaveAttribute('aria-current');
  });

  it('shows the application mark when one is passed', () => {
    render(NavRail, { items, selectedId: 'remote', ariaLabel: 'Primary', mark });

    expect(screen.getByTestId('mark')).toBeTruthy();
  });

  it('omits the mark when none is passed', () => {
    render(NavRail, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    expect(screen.queryByTestId('mark')).toBeNull();
  });

  it('is reachable by keyboard', async () => {
    render(NavRail, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    await userEvent.tab();
    expect(screen.getByRole('link', { name: 'Remote' })).toHaveFocus();
  });
});
