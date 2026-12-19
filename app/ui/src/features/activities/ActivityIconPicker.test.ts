import { render, screen, within } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import type { HubHttpClient } from '../../lib/services/http';
import { activityIconPaths } from '../../lib/icons/item-icons';
import { customIconsFixture, iconNamesFixture } from '../../test/fixtures/icons';
import ActivityIconPicker from './ActivityIconPicker.svelte';

function open(value: string) {
  const get = vi.fn(async (path: string) =>
    path === '/api/icons' ? iconNamesFixture : customIconsFixture,
  );
  const http = { baseUrl: '', get, post: vi.fn(), request: vi.fn(), getBlob: vi.fn() };
  const onchange = vi.fn();
  render(ActivityIconPicker, {
    label: 'Icon',
    value,
    activity: { name: 'Movie night' },
    onchange,
    http: http as unknown as HubHttpClient,
    snackbar: { show: vi.fn(() => 1) },
  });
  return { onchange };
}

const tiles = () => within(screen.getByRole('radiogroup', { name: 'Icon' })).getAllByRole('radio');

describe('ActivityIconPicker', () => {
  it('offers the 28 activity icons first, then the Hub’s and the stock icons', async () => {
    open('music.png');
    await screen.findByRole('radio', { name: /^Kodi / });

    expect(screen.getByRole('radio', { name: 'Music' })).toBeChecked();
    expect(
      tiles()
        .slice(0, 28)
        .map((tile) => tile.getAttribute('value')),
    ).toContain('night.png');
    expect(screen.getByText('32 icons')).toBeInTheDocument();
    await userEvent.click(
      screen.getByRole('button', { name: 'Show remote-only icons without Hub previews' }),
    );
    expect(screen.getByText(/^6\d\d icons$/)).toBeInTheDocument();
  });

  it('selects an icon stored without `.png`, or in capitals, on its choice', async () => {
    open('MUSIC');

    expect(screen.getByRole('radio', { name: 'Music' })).toBeChecked();
  });

  it('keeps Custom drawn from the activity’s name, as the remotes draw it', () => {
    open('generic.png');

    const custom = screen.getByRole('radio', { name: 'Other' }).closest('label');
    const drawn = activityIconPaths({ name: 'Movie night', icon: 'generic.png' });
    expect(custom?.querySelector('path')?.getAttribute('d')).toBe(drawn[0]);
  });

  it('gives back a stock icon by its file', async () => {
    const { onchange } = open('music.png');
    await userEvent.click(
      await screen.findByRole('button', { name: 'Show remote-only icons without Hub previews' }),
    );
    await userEvent.type(screen.getByRole('searchbox', { name: 'Search icons' }), '212.png');
    await userEvent.click(await screen.findByRole('radio', { name: /^Window Blinds/ }));

    expect(onchange).toHaveBeenCalledWith('212.png');
  });
});
