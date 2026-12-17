import { afterEach, describe, expect, it, vi } from 'vitest';
import { copyText } from './clipboard';
import { trapFocus } from './focus-trap';

afterEach(() => {
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe('copyText', () => {
  it('uses the Clipboard API in a secure context', async () => {
    const writeText = vi.fn(async () => undefined);
    vi.stubGlobal('isSecureContext', true);
    vi.stubGlobal('navigator', { clipboard: { writeText } });
    await expect(copyText('hello')).resolves.toBe(true);
    expect(writeText).toHaveBeenCalledWith('hello');
  });

  it('copies a selection over plain HTTP, where the API is missing', async () => {
    vi.stubGlobal('isSecureContext', false);
    const exec = vi.fn(() => true);
    Object.defineProperty(document, 'execCommand', { value: exec, configurable: true });
    await expect(copyText('hello')).resolves.toBe(true);
    expect(exec).toHaveBeenCalledWith('copy');
    expect(document.querySelector('textarea')).toBeNull();
  });

  it('says when nothing was copied', async () => {
    vi.stubGlobal('isSecureContext', false);
    Object.defineProperty(document, 'execCommand', {
      value: () => {
        throw new Error('denied');
      },
      configurable: true,
    });
    await expect(copyText('hello')).resolves.toBe(false);
    await expect(copyText('')).resolves.toBe(false);
  });

  it('keeps the selection when a sheet traps the focus, and gives the focus back', async () => {
    vi.stubGlobal('isSecureContext', false);
    const sheet = document.createElement('div');
    sheet.innerHTML = '<input value="token" /><button>Copy</button>';
    document.body.appendChild(sheet);
    const trap = trapFocus(sheet);
    const button = sheet.querySelector('button')!;
    button.focus();
    let focused: Element | null = null;
    let selected = '';
    Object.defineProperty(document, 'execCommand', {
      value: () => {
        focused = document.activeElement;
        const area = focused as HTMLTextAreaElement;
        selected = area.value?.slice(area.selectionStart ?? 0, area.selectionEnd ?? 0) ?? '';
        return true;
      },
      configurable: true,
    });
    try {
      await expect(copyText('pat_secret')).resolves.toBe(true);
      expect(focused).toBeInstanceOf(HTMLTextAreaElement);
      expect(selected).toBe('pat_secret');
      expect(document.activeElement).toBe(button);
    } finally {
      trap.release();
      sheet.remove();
    }
  });

  it('writes the text from the copy event, whatever is selected', async () => {
    vi.stubGlobal('isSecureContext', false);
    const setData = vi.fn();
    Object.defineProperty(document, 'execCommand', {
      value: () => {
        const event = new Event('copy', { cancelable: true }) as ClipboardEvent;
        Object.defineProperty(event, 'clipboardData', { value: { setData } });
        document.body.dispatchEvent(event);
        return event.defaultPrevented;
      },
      configurable: true,
    });
    await expect(copyText('hello')).resolves.toBe(true);
    expect(setData).toHaveBeenCalledWith('text/plain', 'hello');
  });
});
