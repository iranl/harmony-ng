import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it } from 'vitest';
import BottomBar, { type NavigationItem } from './BottomBar.svelte';

const items: readonly NavigationItem[] = ['remote', 'activities', 'devices', 'settings'].map(
  (id) => ({
    id,
    label: id[0].toUpperCase() + id.slice(1),
    href: `#/${id}`,
    icon: { regular: [`M0,0H${id}`], fill: [`M0,0F${id}`] },
  }),
);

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

  it('draws the selected item in fill and the others in regular', () => {
    const { container } = render(BottomBar, { items, selectedId: 'devices', ariaLabel: 'Primary' });

    const drawn = [...container.querySelectorAll('.bottom-bar__icon path')].map((p) =>
      p.getAttribute('d'),
    );
    expect(drawn).toEqual(['M0,0Hremote', 'M0,0Hactivities', 'M0,0Fdevices', 'M0,0Hsettings']);
  });

  it('is reachable by keyboard', async () => {
    render(BottomBar, { items, selectedId: 'remote', ariaLabel: 'Primary' });

    await userEvent.tab();
    expect(screen.getByRole('link', { name: 'Remote' })).toHaveFocus();
  });
});
