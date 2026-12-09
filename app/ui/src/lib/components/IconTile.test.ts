import { createRawSnippet } from 'svelte';
import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import IconTile from './IconTile.svelte';

const icon = createRawSnippet(() => ({
  render: () => '<svg data-testid="icon" aria-hidden="true"></svg>',
}));

describe('IconTile', () => {
  it('is decorative by default', () => {
    render(IconTile, { props: { icon } });

    expect(screen.getByTestId('icon')).toBeInTheDocument();
    expect(screen.queryByRole('img')).not.toBeInTheDocument();
  });

  it('takes a label when it stands alone', () => {
    render(IconTile, { props: { icon, label: 'Play' } });

    expect(screen.getByRole('img', { name: 'Play' })).toBeInTheDocument();
  });

  it('marks the active item', () => {
    const { container } = render(IconTile, { props: { icon, active: true } });

    expect(container.querySelector('[data-active]')).toHaveAttribute('data-active', 'true');
  });

  it('hides a decorative tile from assistive technology', () => {
    const { container } = render(IconTile, { props: { icon } });

    expect(container.querySelector('.icon-tile')).toHaveAttribute('aria-hidden', 'true');
  });
});
