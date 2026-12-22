import { render, screen, waitFor } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import CodeBlock from './CodeBlock.svelte';
import * as clipboard from './clipboard';
import { appSnackbar } from './snackbar.svelte.js';

const copy = { label: 'Copy', done: 'Copied.', failed: 'Could not copy.' };

afterEach(() => {
  appSnackbar().clear();
  vi.restoreAllMocks();
});

describe('CodeBlock', () => {
  it('shows the text as it is, named and focusable for scrolling', () => {
    render(CodeBlock, { label: 'Interfaces', text: 'ath0  Link\n  inet 192.0.2.10' });
    const block = screen.getByLabelText('Interfaces');
    expect(block.textContent).toBe('ath0  Link\n  inet 192.0.2.10');
    expect(block).toHaveAttribute('tabindex', '0');
    expect(screen.queryByRole('button')).toBeNull();
  });

  it('copies the text and says how it went', async () => {
    const copyText = vi.spyOn(clipboard, 'copyText').mockResolvedValueOnce(true);
    render(CodeBlock, { label: 'YAML', text: 'a: 1', copy });
    await userEvent.click(screen.getByRole('button', { name: 'Copy' }));
    expect(copyText).toHaveBeenCalledWith('a: 1');
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Copied.'));

    appSnackbar().clear();
    copyText.mockResolvedValueOnce(false);
    await userEvent.click(screen.getByRole('button', { name: 'Copy' }));
    await waitFor(() => expect(appSnackbar().current?.message).toBe('Could not copy.'));
  });
});
