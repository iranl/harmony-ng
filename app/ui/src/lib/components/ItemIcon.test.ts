import { fireEvent, render } from '@testing-library/svelte';
import { tick } from 'svelte';
import { describe, expect, it } from 'vitest';
import { uploadedIconVersions } from '../services/customIcons';
import ItemIcon from './ItemIcon.svelte';

const drawing = ['M0 0h256v256H0z'];

describe('ItemIcon', () => {
  it('shows the picture the Hub keeps for the item', () => {
    const { container } = render(ItemIcon, { icon: 'device_42.png', paths: drawing });

    expect(container.querySelector('img')).toHaveAttribute('src', '/assets/icons/device_42.png');
    expect(container.querySelector('svg')).toBeNull();
  });

  it('reads the picture again after another one was uploaded under its name', async () => {
    const { container } = render(ItemIcon, { icon: 'device_43.png', paths: drawing });
    uploadedIconVersions.set('device_43.png', 7);
    await tick();

    expect(container.querySelector('img')).toHaveAttribute(
      'src',
      '/assets/icons/device_43.png?v=7',
    );
  });

  it('shows a stock image kept from the Logitech archive', () => {
    const { container } = render(ItemIcon, { icon: 'bulb_on.png', paths: drawing });

    expect(container.querySelector('img')).toHaveAttribute('src', '/assets/icons/bulb_on.png');
  });

  it('draws a keyword', () => {
    const { container } = render(ItemIcon, { icon: 'xbox.png', paths: drawing });

    expect(container.querySelector('img')).toBeNull();
    expect(container.querySelector('svg path')).toHaveAttribute('d', drawing[0]);
  });

  it('draws the keyword when the Hub has no such picture', async () => {
    const { container } = render(ItemIcon, { icon: 'custom_gone.png', paths: drawing });

    await fireEvent.error(container.querySelector('img')!);

    expect(container.querySelector('img')).toBeNull();
    expect(container.querySelector('svg')).not.toBeNull();
  });
});
