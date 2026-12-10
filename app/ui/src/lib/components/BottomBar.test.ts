import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it } from 'vitest';
import BottomBar, { type NavigationItem } from './BottomBar.svelte';

const icon = createRawSnippet(() => ({ render: () => '<svg></svg>' }));

const items: readonly NavigationItem[] = [
  { id: 'remote', label: 'Remote', href: '#/remote', icon },
  { id: 'activities', label: 'Activities', href: '#/activities', icon },
  { id: 'devices', label: 'Devices', href: '#/devices', icon },
  { id: 'settings', label: 'Settings', href: '#/settings', icon },
];

describe('BottomBar', () => {
  it('renders four labelled links in a named navigation', () => {
    render(BottomBar, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    const nav = screen.getByRole('navigation', { name: 'Primary' });
    expect(nav).toBeTruthy();
    expect(screen.getAllByRole('link')).toHaveLength(4);
    for (const item of items) {
      expect(screen.getByRole('link', { name: item.label })).toHaveAttribute('href', item.href);
    }
  });

  it('marks only the selected tab as the current page', () => {
    render(BottomBar, { items, selectedId: 'devices', ariaLabel: 'Primary' });

    expect(screen.getByRole('link', { name: 'Devices' })).toHaveAttribute('aria-current', 'page');
    expect(screen.getByRole('link', { name: 'Remote' })).not.toHaveAttribute('aria-current');
    expect(screen.getByRole('link', { name: 'Activities' })).not.toHaveAttribute('aria-current');
    expect(screen.getByRole('link', { name: 'Settings' })).not.toHaveAttribute('aria-current');
  });

  it('is reachable by keyboard', async () => {
    render(BottomBar, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    await userEvent.tab();
    expect(screen.getByRole('link', { name: 'Remote' })).toHaveFocus();
  });
});
