import { fireEvent, render, screen } from '@testing-library/svelte';
import { createRawSnippet, tick } from 'svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import userEvent from '@testing-library/user-event';
import Banner from './Banner.svelte';

const icon = createRawSnippet(() => ({
  render: () => '<svg width="16" height="16"></svg>',
}));

/** Two rendered frames, then Svelte's flush: the banner sets its text after one frame. */
async function frames(): Promise<void> {
  await new Promise<void>((resolve) =>
    requestAnimationFrame(() => requestAnimationFrame(() => resolve())),
  );
  await tick();
}

afterEach(() => {
  document.body.innerHTML = '';
});

describe('Banner', () => {
  it('shows a standing condition as a polite status', async () => {
    render(Banner, { tone: 'warning', message: 'Dry run is on.' });
    await frames();

    expect(screen.getByRole('status')).toHaveTextContent('Dry run is on.');
  });

  it('shows an unreachable Hub assertively', async () => {
    render(Banner, { tone: 'error', message: 'Hub unreachable.' });
    await frames();

    expect(screen.getByRole('alert')).toHaveTextContent('Hub unreachable.');
  });

  it('adds the message after the live region is already mounted', async () => {
    render(Banner, { tone: 'info', message: 'Update ready.' });

    const status = screen.getByRole('status');
    expect(status).toBeInTheDocument();
    expect(status).not.toHaveTextContent('Update ready.');

    // Not in the same task: the empty region must reach a rendered frame first.
    await tick();
    await tick();
    expect(status).not.toHaveTextContent('Update ready.');

    await frames();

    expect(status).toHaveTextContent('Update ready.');
  });

  it('does the same for an assertive error live region', async () => {
    render(Banner, { tone: 'error', message: 'Hub unreachable.' });

    const alert = screen.getByRole('alert');
    expect(alert).not.toHaveTextContent('Hub unreachable.');

    await frames();

    expect(alert).toHaveTextContent('Hub unreachable.');
  });

  it('renders the action and its leading icon', async () => {
    render(Banner, {
      tone: 'error',
      message: 'Hub unreachable.',
      action: { label: 'Retry', onclick: vi.fn() },
      icon,
    });
    await frames();

    expect(screen.getByRole('alert')).toHaveTextContent('Hub unreachable.');
    expect(screen.getByRole('alert')).not.toHaveTextContent('Retry');
    expect(screen.getByRole('button', { name: 'Retry' })).toBeInTheDocument();
  });

  it('calls the action when its button is pressed', async () => {
    const retry = vi.fn();
    render(Banner, {
      tone: 'info',
      message: 'Update ready.',
      action: { label: 'Retry', onclick: retry },
    });

    await fireEvent.click(screen.getByRole('button', { name: 'Retry' }));

    expect(retry).toHaveBeenCalledTimes(1);
  });

  it('offers a close button named by its label when the condition may be put aside', async () => {
    const onclick = vi.fn();
    render(Banner, {
      message: 'Version 4.1.0 is available.',
      dismiss: { label: 'Hide until the next version', onclick },
    });
    await frames();

    await fireEvent.click(screen.getByRole('button', { name: 'Hide until the next version' }));
    expect(onclick).toHaveBeenCalledTimes(1);
  });

  it('shows its action busy, without running it again, while it runs', async () => {
    const onclick = vi.fn();
    render(Banner, { message: 'Hub unreachable', action: { label: 'Retry', onclick, busy: true } });

    const retry = screen.getByRole('button', { name: 'Retry' });
    expect(retry).toHaveAttribute('aria-busy', 'true');
    await userEvent.click(retry);
    expect(onclick).not.toHaveBeenCalled();
  });
});
