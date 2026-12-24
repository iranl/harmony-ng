import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet } from 'svelte';
import { describe, expect, it, vi } from 'vitest';
import SaveBar from './SaveBar.svelte';
import { appSnackbar } from './snackbar.svelte.js';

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

  it('puts the other buttons before Save, off whenever Save is', () => {
    const secondary = createRawSnippet((off: () => boolean) => ({
      render: () => `<button type="button"${off() ? ' disabled' : ''}>Save and restart</button>`,
    }));
    const { unmount } = render(SaveBar, {
      label: 'Save',
      dirty: false,
      secondary,
      onsave: vi.fn(),
    });
    const restart = screen.getByRole('button', { name: 'Save and restart' });
    expect(restart).toBeDisabled();
    expect(restart.compareDocumentPosition(screen.getByRole('button', { name: 'Save' }))).toBe(
      Node.DOCUMENT_POSITION_FOLLOWING,
    );
    unmount();
    render(SaveBar, { label: 'Save', dirty: true, secondary, onsave: vi.fn() });
    expect(screen.getByRole('button', { name: 'Save and restart' })).toBeEnabled();
  });

  it('turns every button off while another action of the form runs', () => {
    const secondary = createRawSnippet((off: () => boolean) => ({
      render: () => `<button type="button"${off() ? ' disabled' : ''}>Save and restart</button>`,
    }));
    render(SaveBar, { label: 'Save', dirty: true, locked: true, secondary, onsave: vi.fn() });
    expect(screen.getByRole('button', { name: 'Save' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Save and restart' })).toBeDisabled();
  });

  it('keeps the app snackbar above it while it is shown', () => {
    vi.spyOn(HTMLElement.prototype, 'offsetHeight', 'get').mockReturnValue(68);
    const { unmount } = render(SaveBar, { label: 'Save', dirty: true, onsave: vi.fn() });
    vi.restoreAllMocks();
    expect(appSnackbar().clearance).toBe(68);

    unmount();
    expect(appSnackbar().clearance).toBe(0);
  });

  it('announces a problem that turns Save off', async () => {
    const props = { label: 'Save', dirty: true, onsave: vi.fn() };
    const { container, rerender } = render(SaveBar, props);
    const live = container.querySelector('[aria-live="polite"]');
    expect(live).toHaveTextContent('');
    await rerender({ problem: 'Enter a name.' });
    expect(live).toHaveTextContent('Enter a name.');
  });
});
