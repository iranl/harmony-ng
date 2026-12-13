import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import SaveBar from './SaveBar.svelte';

describe('SaveBar', () => {
  it('stays off until something changed', () => {
    render(SaveBar, { label: 'Save', dirty: false, onsave: vi.fn() });
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
  });

  it('saves a changed form', async () => {
    const onsave = vi.fn();
    render(SaveBar, { label: 'Save', dirty: true, onsave });
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
    expect(onsave).toHaveBeenCalledTimes(1);
  });

  it('shows the first problem of a changed form and keeps it from being saved', () => {
    render(SaveBar, { label: 'Save', dirty: true, problem: 'Enter a name.', onsave: vi.fn() });
    expect(screen.getByText('Enter a name.')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
  });

  it('says nothing of a problem in a form not changed yet', () => {
    render(SaveBar, { label: 'Save', dirty: false, problem: 'Enter a name.', onsave: vi.fn() });
    expect(screen.queryByText('Enter a name.')).toBeNull();
  });
});
