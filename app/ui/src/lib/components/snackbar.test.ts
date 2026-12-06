import { act, fireEvent, render, screen } from '@testing-library/svelte';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import Snackbar from './Snackbar.svelte';
import { SnackbarService } from './snackbar.svelte.js';

let service: SnackbarService;

beforeEach(() => {
  vi.useFakeTimers();
  service = new SnackbarService();
  render(Snackbar, { service, dismissLabel: 'Dismiss' });
});

afterEach(() => {
  vi.useRealTimers();
});

describe('Snackbar', () => {
  it('announces the current message in a polite live region', async () => {
    await act(() => service.show('Saved.'));

    const region = screen.getByRole('status');
    expect(region).toHaveAttribute('aria-live', 'polite');
    expect(region).toHaveTextContent('Saved.');
  });

  it('shows queued messages one after the other', async () => {
    await act(() => service.show('First'));
    await act(() => service.show('Second'));

    expect(screen.getByRole('status')).toHaveTextContent('First');

    await act(() => vi.advanceTimersByTime(4000));
    expect(screen.getByRole('status')).toHaveTextContent('Second');
  });

  it('keeps an action snackbar for eight seconds', async () => {
    await act(() =>
      service.show('Could not reach the Hub', { action: { label: 'Retry', onclick: vi.fn() } }),
    );

    await act(() => vi.advanceTimersByTime(4000));
    expect(screen.getByText('Could not reach the Hub')).toBeInTheDocument();

    await act(() => vi.advanceTimersByTime(4000));
    expect(screen.queryByText('Could not reach the Hub')).toBeNull();
  });

  it('runs the action and dismisses the snackbar', async () => {
    const onclick = vi.fn();
    await act(() =>
      service.show('Could not reach the Hub', { action: { label: 'Retry', onclick } }),
    );

    await fireEvent.click(screen.getByRole('button', { name: 'Retry' }));

    expect(onclick).toHaveBeenCalledTimes(1);
    expect(service.current).toBeNull();
  });

  it('dismisses on the dismiss button', async () => {
    await act(() => service.show('Saved.'));

    await fireEvent.click(screen.getByRole('button', { name: 'Dismiss' }));

    expect(service.current).toBeNull();
    expect(screen.queryByText('Saved.')).toBeNull();
  });

  it('pauses while the pointer is over it and resumes with the remaining time', async () => {
    await act(() => service.show('Saved.'));
    const surface = screen.getByRole('group');

    await act(() => vi.advanceTimersByTime(1000));
    await fireEvent.pointerEnter(surface);
    await act(() => vi.advanceTimersByTime(30000));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await fireEvent.pointerLeave(surface);
    await act(() => vi.advanceTimersByTime(2999));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await act(() => vi.advanceTimersByTime(1));
    expect(screen.queryByText('Saved.')).toBeNull();
  });

  it('pauses while the focus is inside and resumes when it leaves', async () => {
    await act(() => service.show('Saved.'));
    const dismiss = screen.getByRole('button', { name: 'Dismiss' });

    await act(() => vi.advanceTimersByTime(1000));
    await act(() => dismiss.focus());
    await act(() => vi.advanceTimersByTime(30000));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await act(() => dismiss.blur());
    await act(() => vi.advanceTimersByTime(2999));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await act(() => vi.advanceTimersByTime(1));
    expect(screen.queryByText('Saved.')).toBeNull();
  });

  it('resumes only once the pointer and the focus have both left', async () => {
    await act(() => service.show('Saved.'));
    const dismiss = screen.getByRole('button', { name: 'Dismiss' });
    const surface = screen.getByRole('group');

    await act(() => vi.advanceTimersByTime(1000));
    await act(() => dismiss.focus());
    await fireEvent.pointerEnter(surface);

    await act(() => dismiss.blur());
    await act(() => vi.advanceTimersByTime(30000));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await fireEvent.pointerLeave(surface);
    await act(() => vi.advanceTimersByTime(2999));
    expect(screen.getByText('Saved.')).toBeInTheDocument();

    await act(() => vi.advanceTimersByTime(1));
    expect(screen.queryByText('Saved.')).toBeNull();
  });
});
