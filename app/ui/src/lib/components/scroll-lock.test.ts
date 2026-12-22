import { afterEach, describe, expect, it } from 'vitest';
import { lockScroll } from './scroll-lock';

function scrollbarGap(): number {
  return Math.max(0, window.innerWidth - document.documentElement.clientWidth);
}

afterEach(() => {
  document.body.style.overflow = '';
  document.body.style.paddingRight = '';
});

describe('lockScroll', () => {
  it('stops the body scrolling and restores the previous value', () => {
    const body = document.body;
    body.style.overflow = 'auto';

    const release = lockScroll();
    expect(body.style.overflow).toBe('hidden');

    release();
    expect(body.style.overflow).toBe('auto');
  });

  it('keeps the scrollbar gap so the page does not jump', () => {
    const body = document.body;
    body.style.paddingRight = '5px';
    const gap = scrollbarGap();

    const release = lockScroll();
    expect(body.style.paddingRight).toBe(`${5 + gap}px`);

    release();
    expect(body.style.paddingRight).toBe('5px');
  });

  it('stays locked until every lock is released', () => {
    const body = document.body;

    const releaseSheet = lockScroll();
    const releaseDialog = lockScroll();
    expect(body.style.overflow).toBe('hidden');

    releaseSheet();
    expect(body.style.overflow).toBe('hidden');

    releaseDialog();
    expect(body.style.overflow).toBe('');
  });

  it('ignores a release called twice', () => {
    const body = document.body;

    const release = lockScroll();
    release();
    release();

    expect(body.style.overflow).toBe('');
  });

  it('does not release the lock of another overlay when one closes twice', () => {
    const body = document.body;

    const releaseSheet = lockScroll();
    const releaseDialog = lockScroll();
    releaseDialog();
    releaseDialog();

    expect(body.style.overflow).toBe('hidden');

    releaseSheet();
    expect(body.style.overflow).toBe('');
  });
});
