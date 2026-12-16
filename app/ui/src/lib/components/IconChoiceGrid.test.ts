import { fireEvent, render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import IconChoiceGrid from './IconChoiceGrid.svelte';

const choices = [
  { key: 'tv', label: 'TV', paths: ['M0 0h1'] },
  { key: 'fan', label: 'Fan', paths: ['M1 1h1'] },
];

describe('IconChoiceGrid', () => {
  it('is one choice among named icons, the chosen one checked', async () => {
    const onchange = vi.fn();
    render(IconChoiceGrid, { label: 'Icon', choices, value: 'fan', onchange });

    const group = screen.getByRole('radiogroup', { name: 'Icon' });
    expect(group).toContainElement(screen.getByRole('radio', { name: 'Fan', checked: true }));
    expect(screen.getByRole('radio', { name: 'TV' })).not.toBeChecked();

    await userEvent.click(screen.getByRole('radio', { name: 'TV' }));
    expect(onchange).toHaveBeenCalledWith('tv');
  });

  it('draws an image the Hub serves, and the icon in its place when it does not load', async () => {
    const { container } = render(IconChoiceGrid, {
      label: 'Icon',
      choices: [{ key: 'tv.png', label: 'TV', paths: ['M0 0h1'], image: '/assets/icons/tv.png' }],
      value: '',
      onchange: vi.fn(),
    });

    const image = container.querySelector('img')!;
    expect(image).toHaveAttribute('src', '/assets/icons/tv.png');
    // Decorative: the tile's name is the radio's name.
    expect(image).toHaveAttribute('alt', '');
    expect(container.querySelector('svg')).toBeNull();

    await fireEvent.error(image);

    expect(container.querySelector('img')).toBeNull();
    expect(container.querySelector('svg path')).toHaveAttribute('d', 'M0 0h1');
  });

  it('offers a named delete button on deletable choices only, apart from the choice', async () => {
    const ondelete = vi.fn();
    const onchange = vi.fn();
    render(IconChoiceGrid, {
      label: 'Icon',
      choices: [...choices, { key: 'custom_kodi.png', label: 'Kodi', paths: [], deletable: true }],
      value: 'tv',
      onchange,
      ondelete,
      deleteLabel: (choice: { label: string }) => `Delete ${choice.label}`,
    });

    expect(screen.getAllByRole('button')).toHaveLength(1);
    await userEvent.click(screen.getByRole('button', { name: 'Delete Kodi' }));

    expect(ondelete).toHaveBeenCalledWith(expect.objectContaining({ key: 'custom_kodi.png' }));
    expect(onchange).not.toHaveBeenCalled();
  });

  it('offers no delete button without a handler', () => {
    render(IconChoiceGrid, {
      label: 'Icon',
      choices: [{ key: 'custom_kodi.png', label: 'Kodi', paths: [], deletable: true }],
      value: '',
      onchange: vi.fn(),
    });

    expect(screen.queryByRole('button')).toBeNull();
  });
});
