import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import Badge from './Badge.svelte';

describe('Badge', () => {
  it('renders its label', () => {
    render(Badge, { props: { label: 'Bluetooth' } });

    expect(screen.getByText('Bluetooth')).toBeInTheDocument();
  });

  it('is lit for a state that is on', () => {
    render(Badge, { props: { label: 'IR', active: true } });

    expect(screen.getByText('IR')).toHaveClass('active');
  });

  it('draws an icon before its label, hidden from assistive technology', () => {
    render(Badge, { props: { label: 'Hidden on remote', icon: ['M0 0h256v256H0z'] } });

    const badge = screen.getByText('Hidden on remote');
    const svg = badge.querySelector('svg');
    expect(svg).toHaveAttribute('aria-hidden', 'true');
    expect(svg?.querySelector('path')).toHaveAttribute('d', 'M0 0h256v256H0z');
    expect(badge.textContent).toBe('Hidden on remote');
  });

  it('draws no icon without one', () => {
    render(Badge, { props: { label: 'IR' } });

    expect(screen.getByText('IR').querySelector('svg')).toBeNull();
  });
});
