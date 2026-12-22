import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import {
  SNACKBAR_ACTION_DURATION,
  SNACKBAR_INFO_DURATION,
  SnackbarService,
  appSnackbar,
  showFailure,
} from './snackbar.svelte.js';

beforeEach(() => {
  vi.useFakeTimers();
});

afterEach(() => {
  vi.useRealTimers();
});

describe('SnackbarService', () => {
  it('keeps a failure as long as a snackbar with an action', () => {
    const service = new SnackbarService();

    showFailure(service, 'The Hub refused');

    expect(service.current?.duration).toBe(SNACKBAR_ACTION_DURATION);
  });

  it('shows one snackbar at a time and keeps the others queued', () => {
    const service = new SnackbarService();

    service.show('First');
    service.show('Second');

    expect(service.current?.message).toBe('First');

    vi.advanceTimersByTime(SNACKBAR_INFO_DURATION);

    expect(service.current?.message).toBe('Second');
  });

  it('keeps an information snackbar for four seconds', () => {
    const service = new SnackbarService();
    service.show('Saved');

    vi.advanceTimersByTime(SNACKBAR_INFO_DURATION - 1);
    expect(service.current?.message).toBe('Saved');

    vi.advanceTimersByTime(1);
    expect(service.current).toBeNull();
  });

  it('keeps a snackbar with an action for eight seconds', () => {
    const service = new SnackbarService();
    service.show('Could not reach the Hub', { action: { label: 'Retry', onclick: vi.fn() } });

    vi.advanceTimersByTime(SNACKBAR_INFO_DURATION);
    expect(service.current?.message).toBe('Could not reach the Hub');

    vi.advanceTimersByTime(SNACKBAR_ACTION_DURATION - SNACKBAR_INFO_DURATION);
    expect(service.current).toBeNull();
  });

  it('dismisses the current snackbar and shows the next one', () => {
    const service = new SnackbarService();
    service.show('First');
    service.show('Second');

    service.dismiss();

    expect(service.current?.message).toBe('Second');
  });

  it('removes a queued snackbar by id without touching the current one', () => {
    const service = new SnackbarService();
    service.show('First');
    const second = service.show('Second');

    service.dismiss(second);

    expect(service.current?.message).toBe('First');
    vi.advanceTimersByTime(SNACKBAR_INFO_DURATION);
    expect(service.current).toBeNull();
  });

  it('pauses and resumes with the remaining time, not a full restart', () => {
    const service = new SnackbarService();
    service.show('Saved');

    vi.advanceTimersByTime(1000);
    service.pause();
    vi.advanceTimersByTime(30000);
    expect(service.current?.message).toBe('Saved');

    service.resume();
    vi.advanceTimersByTime(2999);
    expect(service.current?.message).toBe('Saved');

    vi.advanceTimersByTime(1);
    expect(service.current).toBeNull();
  });

  it('ignores a repeated pause or resume', () => {
    const service = new SnackbarService();
    service.show('Saved');

    vi.advanceTimersByTime(500);
    service.pause();
    service.pause();
    vi.advanceTimersByTime(30000);
    expect(service.current?.message).toBe('Saved');

    service.resume();
    service.resume();
    vi.advanceTimersByTime(3499);
    expect(service.current?.message).toBe('Saved');

    vi.advanceTimersByTime(1);
    expect(service.current).toBeNull();
  });

  it('does not restart a running timer when resume is called', () => {
    const service = new SnackbarService();
    service.show('Saved');

    vi.advanceTimersByTime(1000);
    service.resume();
    vi.advanceTimersByTime(2999);
    expect(service.current?.message).toBe('Saved');

    vi.advanceTimersByTime(1);
    expect(service.current).toBeNull();
  });

  it('does nothing when pausing an empty queue', () => {
    const service = new SnackbarService();

    service.pause();
    service.resume();

    expect(service.current).toBeNull();
  });

  it('stops the timer and empties the queue on clear', () => {
    const service = new SnackbarService();
    service.show('First');
    service.show('Second');

    service.clear();
    vi.advanceTimersByTime(SNACKBAR_ACTION_DURATION);

    expect(service.current).toBeNull();
  });
});

describe('SnackbarService.keepAbove', () => {
  it('leaves room for the tallest bar under it, until each bar goes', () => {
    const service = new SnackbarService();
    expect(service.clearance).toBe(0);

    let height = 56;
    const releaseFirst = service.keepAbove(() => height);
    const releaseSecond = service.keepAbove(() => 72);
    expect(service.clearance).toBe(72);

    height = 96;
    expect(service.clearance).toBe(96);
    releaseFirst();
    expect(service.clearance).toBe(72);
    releaseSecond();
    expect(service.clearance).toBe(0);
  });
});

describe('appSnackbar', () => {
  it('returns the same queue on every call', () => {
    expect(appSnackbar()).toBeInstanceOf(SnackbarService);
    expect(appSnackbar()).toBe(appSnackbar());
  });
});
