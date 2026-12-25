import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import WizardSteps from './WizardSteps.svelte';

const steps = [
  { id: 'name', label: 'Name' },
  { id: 'devices', label: 'Devices' },
  { id: 'review', label: 'Review' },
];

describe('WizardSteps', () => {
  it('marks the current step and locks the ones not reached yet', async () => {
    const user = userEvent.setup();
    const onselect = vi.fn();

    render(WizardSteps, {
      props: { label: 'Steps', counter: 'Step 2 of 3', steps, current: 1, reachable: 1, onselect },
    });

    expect(screen.getByRole('navigation', { name: 'Steps' })).toHaveTextContent('Step 2 of 3');
    expect(screen.getByRole('button', { name: 'Devices' })).toHaveAttribute('aria-current', 'step');
    expect(screen.getByRole('button', { name: 'Review' })).toBeDisabled();

    await user.click(screen.getByRole('button', { name: 'Name' }));
    expect(onselect).toHaveBeenCalledWith(0);
  });

  it('reopens no step without `onselect`', () => {
    render(WizardSteps, {
      props: { label: 'Steps', counter: 'Step 3 of 3', steps, current: 2, reachable: 2 },
    });

    expect(screen.getByRole('button', { name: 'Name' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Devices' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Review' })).toBeEnabled();
  });
});
