import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import Progress, { MAX_SEGMENTS } from './Progress.svelte';

describe('Progress', () => {
  it('shows a named indeterminate bar without a value', () => {
    render(Progress, { props: { label: 'Saving the activity' } });

    const bar = screen.getByRole('progressbar', { name: 'Saving the activity' });
    expect(bar).not.toHaveAttribute('aria-valuenow');
  });

  it('shows a stepped meter with an accessible value', () => {
    render(Progress, {
      props: { label: 'Updating the remote', variant: 'stepped', value: 3, max: 5 },
    });

    const meter = screen.getByRole('progressbar', { name: 'Updating the remote' });
    expect(meter).toHaveAttribute('aria-valuemin', '0');
    expect(meter).toHaveAttribute('aria-valuemax', '5');
    expect(meter).toHaveAttribute('aria-valuenow', '3');
  });

  it('clamps a value outside the range', () => {
    const { unmount } = render(Progress, {
      props: { label: 'Steps', variant: 'stepped', value: 9, max: 4 },
    });

    expect(screen.getByRole('progressbar', { name: 'Steps' })).toHaveAttribute(
      'aria-valuenow',
      '4',
    );

    unmount();

    render(Progress, {
      props: { label: 'Steps', variant: 'stepped', value: -2, max: 4 },
    });

    expect(screen.getByRole('progressbar', { name: 'Steps' })).toHaveAttribute(
      'aria-valuenow',
      '0',
    );
  });

  it('draws one segment per step up to the limit', () => {
    const { container } = render(Progress, {
      props: { label: 'Steps', variant: 'stepped', value: 3, max: MAX_SEGMENTS },
    });

    expect(container.querySelectorAll('.segment')).toHaveLength(MAX_SEGMENTS);
    expect(container.querySelectorAll('.segment.filled')).toHaveLength(3);
  });

  it('draws a single proportional fill for many steps', () => {
    const { container } = render(Progress, {
      props: { label: 'RF update', variant: 'stepped', value: 7500, max: 30000 },
    });

    const segments = container.querySelectorAll<HTMLElement>('.segment');
    expect(segments).toHaveLength(1);
    expect(segments[0].style.width).toBe('25%');
    expect(screen.getByRole('progressbar', { name: 'RF update' })).toHaveAttribute(
      'aria-valuenow',
      '7500',
    );
  });
});
