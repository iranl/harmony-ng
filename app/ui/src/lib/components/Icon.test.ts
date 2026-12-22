import { render } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import Icon from './Icon.svelte';

describe('Icon', () => {
  it('draws every path on the Phosphor grid, 24 px by default', () => {
    const { container } = render(Icon, { props: { paths: ['M0,0H8', 'M8,8H16'] } });
    const svg = container.querySelector('svg');

    expect(svg).toHaveAttribute('viewBox', '0 0 256 256');
    expect(svg).toHaveAttribute('width', '24');
    expect(svg).toHaveAttribute('aria-hidden', 'true');
    expect([...container.querySelectorAll('path')].map((p) => p.getAttribute('d'))).toEqual([
      'M0,0H8',
      'M8,8H16',
    ]);
  });

  it('takes the button size', () => {
    const { container } = render(Icon, { props: { paths: ['M0,0H8'], size: 20 } });

    expect(container.querySelector('svg')).toHaveAttribute('height', '20');
  });
});
