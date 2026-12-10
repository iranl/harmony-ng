import { render, screen } from '@testing-library/svelte';
import { describe, expect, it } from 'vitest';
import SectionLabel from './SectionLabel.svelte';

describe('SectionLabel', () => {
  it('renders a secondary heading with its label', () => {
    render(SectionLabel, { props: { label: 'Devices', id: 'devices-label' } });

    const heading = screen.getByRole('heading', { level: 2, name: 'Devices' });
    expect(heading).toHaveAttribute('id', 'devices-label');
  });

  it('takes a lower heading level inside a sheet or dialog', () => {
    render(SectionLabel, { props: { label: 'Advanced', level: 3 } });

    expect(screen.getByRole('heading', { level: 3, name: 'Advanced' })).toBeInTheDocument();
  });
});
