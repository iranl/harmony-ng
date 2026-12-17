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

  it('announces a repeated message again by clearing the region for a rendered frame', async () => {
    await act(() => service.show('Saved.'));
    await act(() => service.show('Saved.'));
    const region = screen.getByRole('status');

    await act(() => service.dismiss());
    expect(region.textContent?.trim()).toBe('');

    // One frame callback runs before that frame is laid out, so the region is still empty after it.
    await act(() => vi.advanceTimersByTime(20));
    expect(region.textContent?.trim()).toBe('');

    await act(() => vi.advanceTimersByTime(20));
    expect(region).toHaveTextContent('Saved.');
  });

  it('leaves the region empty when the repeated message goes during the clear', async () => {
    await act(() => service.show('Saved.'));
    await act(() => service.show('Saved.'));
    const region = screen.getByRole('status');

    await act(() => service.dismiss());
    // The first frame has run; the second, which would put the text back, is still waiting.
    await act(() => vi.advanceTimersByTime(20));
    await act(() => service.dismiss());
    await act(() => vi.advanceTimersByTime(40));

    expect(region.textContent?.trim()).toBe('');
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

  it('stays above a bar that sticks to the bottom of the window, or rests at the page end', async () => {
    const host = document.querySelector<HTMLElement>('.snackbar');
    expect(host?.style.getPropertyValue('--snackbar-clearance')).toBe('0px');

    let release = () => {};
    await act(() => (release = service.keepAbove(() => 64)));
    expect(host?.style.getPropertyValue('--snackbar-clearance')).toBe(
      'calc(64px + var(--snackbar-bar-rest, 0px))',
    );

    await act(() => release());
    expect(host?.style.getPropertyValue('--snackbar-clearance')).toBe('0px');
  });

  it('keeps the live region mounted and announces only the message', async () => {
    const region = screen.getByRole('status');
    expect(region.textContent?.trim()).toBe('');

    await act(() =>
      service.show('Could not reach the Hub.', { action: { label: 'Retry', onclick: vi.fn() } }),
    );

    expect(screen.getByRole('status')).toBe(region);
    expect(region).toHaveTextContent('Could not reach the Hub.');
    expect(region).not.toHaveTextContent('Retry');
    expect(region).not.toHaveTextContent('Dismiss');
  });

  it('returns the focus to where it came from when the focused snackbar is dismissed', async () => {
    const origin = document.createElement('button');
    origin.textContent = 'Origin';
    document.body.prepend(origin);
    await act(() => service.show('Saved.'));

    origin.focus();
    const dismiss = screen.getByRole('button', { name: 'Dismiss' });
    await fireEvent.focusIn(dismiss, { relatedTarget: origin });
    dismiss.focus();
    await fireEvent.click(dismiss);
    await act(() => Promise.resolve());

    expect(origin).toHaveFocus();
    origin.remove();
  });
});
