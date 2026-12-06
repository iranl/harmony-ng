import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import StatusDot from './StatusDot.svelte';

describe('StatusDot', () => {
  it('always shows its word next to the dot', () => {
    render(StatusDot, { props: { label: 'State unknown', tone: 'attention' } });

    expect(screen.getByText('State unknown')).toBeInTheDocument();
  });

  it('hides the colour-only dot from assistive technology', () => {
    const { container } = render(StatusDot, { props: { label: 'Running', tone: 'live' } });

    expect(container.querySelector('[aria-hidden="true"]')).toBeInTheDocument();
  });

  it('exposes the tone that colours the dot', () => {
    const { container, unmount } = render(StatusDot, {
      props: { label: 'Running', tone: 'live' },
    });

    expect(container.querySelector('[data-tone]')).toHaveAttribute('data-tone', 'live');

    unmount();

    const attention = render(StatusDot, {
      props: { label: 'Needs attention', tone: 'attention' },
    });

    expect(attention.container.querySelector('[data-tone]')).toHaveAttribute(
      'data-tone',
      'attention',
    );
  });
});
