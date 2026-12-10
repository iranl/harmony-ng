import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import Badge from './Badge.svelte';

describe('Badge', () => {
  it('renders its label', () => {
    render(Badge, { props: { label: 'Bluetooth' } });

    expect(screen.getByText('Bluetooth')).toBeInTheDocument();
  });
});
