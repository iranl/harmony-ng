import { describe, expect, it, vi } from 'vitest';
import { HubImages, type HubImageHttp } from './hub-images';

const HUB = 'http://hub.test:8089';

/** A Hub whose images hold their own path; each request waits for `answer()` when `hold` is set. */
function hub(hold = false) {
  const waiting: (() => void)[] = [];
  const getBlob = vi.fn(async (path: string, options?: { signal?: AbortSignal }) => {
    if (hold) await new Promise<void>((resolve) => waiting.push(resolve));
    options?.signal?.throwIfAborted();
    return new Blob([path], { type: 'image/png' });
  });
  return {
    http: { baseUrl: HUB, getBlob } as { baseUrl: string } & HubImageHttp,
    asked: () => getBlob.mock.calls.map(([path]) => path),
    answer: () => waiting.splice(0).forEach((resolve) => resolve()),
  };
}

const signal = new AbortController().signal;
const dataUrl = (text: string) => `data:image/png;base64,${btoa(text)}`;
const settled = () => new Promise((resolve) => setTimeout(resolve, 20));

describe('HubImages', () => {
  it('reads an image through the client, by its path or its address on the Hub, once', async () => {
    const { http, asked } = hub();
    const images = new HubImages();

    expect(await images.load(http, '/assets/icons/a.png', signal)).toBe(
      dataUrl('/assets/icons/a.png'),
    );
    await images.load(http, `${HUB}/assets/icons/a.png`, signal);
    expect(asked()).toEqual(['/assets/icons/a.png']);
  });

  it('keeps the images of two Hubs apart', async () => {
    const { http, asked } = hub();
    const images = new HubImages();
    await images.load(http, '/a.png', signal);
    await images.load({ ...http, baseUrl: 'http://other.test:8089' }, '/a.png', signal);
    expect(asked()).toEqual(['/a.png', '/a.png']);
  });

  it('lets go of the images used longest ago beyond its size', async () => {
    const { http, asked } = hub();
    const images = new HubImages(2 * dataUrl('/a.png').length);
    for (const path of ['/a.png', '/b.png', '/a.png', '/c.png', '/a.png', '/b.png']) {
      await images.load(http, path, signal);
    }
    // `/b.png` made room for `/c.png`: `/a.png` had been used since.
    expect(asked()).toEqual(['/a.png', '/b.png', '/c.png', '/b.png']);
  });

  it('asks for four images at a time, and never for one given up while it waited', async () => {
    const { http, asked, answer } = hub(true);
    const images = new HubImages();
    const scrolledAway = new AbortController();
    const loads = [0, 1, 2, 3, 4, 5].map((index) =>
      images.load(http, `/${index}.png`, index === 4 ? scrolledAway.signal : signal),
    );
    const givenUp = expect(loads[4]).rejects.toMatchObject({ name: 'AbortError' });
    await settled();
    expect(asked()).toEqual(['/0.png', '/1.png', '/2.png', '/3.png']);

    scrolledAway.abort();
    await givenUp;
    answer();
    await settled();
    answer();
    await Promise.all(loads.filter((_, index) => index !== 4));
    expect(asked()).toEqual(['/0.png', '/1.png', '/2.png', '/3.png', '/5.png']);
  });

  it('gives its place to the next image when one fails', async () => {
    const { http } = hub();
    const images = new HubImages();
    vi.mocked(http.getBlob).mockRejectedValue(new Error('404'));
    const failures = Array.from({ length: 6 }, (_, index) =>
      expect(images.load(http, `/${index}.png`, signal)).rejects.toThrow('404'),
    );
    await Promise.all(failures);
  });

  it('does not ask the Hub chosen meanwhile for an image that waited', async () => {
    const { http, asked, answer } = hub(true);
    const images = new HubImages();
    const loads = [0, 1, 2, 3, 4].map((index) => images.load(http, `/${index}.png`, signal));
    const late = expect(loads[4]).rejects.toThrow('another Hub');
    await settled();
    http.baseUrl = 'http://other.test:8089';
    answer();
    await late;
    expect(asked()).toHaveLength(4);
  });
});
