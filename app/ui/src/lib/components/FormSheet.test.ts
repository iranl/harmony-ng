import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { createRawSnippet, tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import FormSheet from './FormSheet.svelte';

const field = createRawSnippet(() => ({
  render: () => '<label>Name <input name="name" /></label>',
}));

const testButton = createRawSnippet(() => ({
  render: () => '<button type="button">Test</button>',
}));

function renderForm(props: Partial<{ error: string | null; busy: boolean }> = {}) {
  const onsubmit = vi.fn();
  const onclose = vi.fn();
  render(FormSheet, {
    open: true,
    title: 'Add a Hub',
    closeLabel: 'Close',
    message: 'Enter its address.',
    submitLabel: 'Add',
    onsubmit,
    onclose,
    children: field,
    actions: testButton,
    ...props,
  });
  return { onsubmit, onclose };
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('FormSheet', () => {
  it('shows the message, the fields and the extra actions before the submit button', async () => {
    renderForm();
    await tick();

    const sheet = screen.getByRole('dialog', { name: 'Add a Hub' });
    expect(sheet).toHaveTextContent('Enter its address.');
    expect(screen.getByLabelText('Name')).toBeInTheDocument();
    const buttons = screen.getAllByRole('button').map((button) => button.textContent?.trim());
    expect(buttons.slice(-2)).toEqual(['Test', 'Add']);
  });

  it('submits on Enter in a field, without reloading the page', async () => {
    const { onsubmit } = renderForm();
    await tick();
    let reloads = true;
    const watch = (event: Event) => (reloads = !event.defaultPrevented);
    document.addEventListener('submit', watch);

    await userEvent.type(screen.getByLabelText('Name'), 'Living{Enter}');
    document.removeEventListener('submit', watch);

    expect(onsubmit).toHaveBeenCalledOnce();
    expect(reloads).toBe(false);
  });

  it('does not submit from its other actions', async () => {
    const { onsubmit } = renderForm();
    await tick();

    await userEvent.click(screen.getByRole('button', { name: 'Test' }));

    expect(onsubmit).not.toHaveBeenCalled();
  });

  it('announces why the last submit failed', async () => {
    renderForm({ error: 'No Hub answers at this address.' });
    await tick();

    expect(screen.getByRole('alert')).toHaveTextContent('No Hub answers at this address.');
  });

  it('closes by the named close button', async () => {
    const { onclose } = renderForm();
    await tick();

    await userEvent.click(screen.getByRole('button', { name: 'Close' }));

    expect(onclose).toHaveBeenCalledOnce();
  });
});
