import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it } from 'vitest';
import type { NavigationItem } from './BottomBar.svelte';
import NavRail from './NavRail.svelte';

const mark = createRawSnippet(() => ({ render: () => '<svg data-testid="mark"></svg>' }));

const items: readonly NavigationItem[] = ['remote', 'activities', 'devices', 'settings'].map(
  (id) => ({
    id,
    label: id[0].toUpperCase() + id.slice(1),
    href: `#/${id}`,
    icon: { regular: [`M0,0H${id}`], fill: [`M0,0F${id}`] },
  }),
);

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

  it('draws the selected item in fill and the others in regular', () => {
    const { container } = render(NavRail, { items, selectedId: 'devices', ariaLabel: 'Primary' });

    const drawn = [...container.querySelectorAll('.nav-rail__icon path')].map((p) =>
      p.getAttribute('d'),
    );
    expect(drawn).toEqual(['M0,0Hremote', 'M0,0Hactivities', 'M0,0Fdevices', 'M0,0Hsettings']);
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
