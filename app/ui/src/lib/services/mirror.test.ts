import { describe, expect, it, vi } from 'vitest';
import { Mirror } from './mirror';

describe('Mirror', () => {
  it('reads a file from the first mirror that answers, once, as JSON or text', async () => {
    const download = vi.fn(async (url: string | URL | Request) =>
      String(url).startsWith('https://a/')
        ? new Response('', { status: 503 })
        : new Response('{"ok":true}'),
    );
    const mirror = new Mirror(['https://a/', 'https://b/'], download as typeof fetch);

    expect(await mirror.json('x.json')).toEqual({ ok: true });
    expect(download.mock.calls.map(([url]) => url)).toEqual([
      'https://a/x.json',
      'https://b/x.json',
    ]);
    expect(await mirror.json('x.json')).toEqual({ ok: true });
    expect(download).toHaveBeenCalledTimes(2);
    // The same file as text is read on its own.
    expect(await mirror.text('x.json')).toBe('{"ok":true}');
    expect(download).toHaveBeenCalledTimes(4);
  });

  it('gives the last mirror’s reason when all fail, and tries again next time', async () => {
    const download = vi.fn(async () => new Response('', { status: 404 }));
    const mirror = new Mirror(['https://a/', 'https://b/'], download as typeof fetch);
    await expect(mirror.text('x')).rejects.toThrow('HTTP 404');
    await expect(mirror.text('x')).rejects.toThrow('HTTP 404');
    expect(download).toHaveBeenCalledTimes(4);
  });
});
