import { render, screen, waitFor } from '@testing-library/svelte';
import { afterEach, describe, expect, it, vi } from 'vitest';
import HubImage from './HubImage.svelte';

/** The page's observers: `show()` says whether the images are on screen. */
function stubObserver() {
  const seen: ((entries: { isIntersecting: boolean }[]) => void)[] = [];
  vi.stubGlobal(
    'IntersectionObserver',
    class {
      constructor(callback: (entries: { isIntersecting: boolean }[]) => void) {
        seen.push(callback);
      }
      observe() {}
      disconnect() {}
    },
  );
  return (isIntersecting: boolean) => seen.forEach((callback) => callback([{ isIntersecting }]));
}

const png = () => new Blob(['png'], { type: 'image/png' });
const hub = (getBlob: () => Promise<Blob>) => ({
  baseUrl: 'http://hub.test:8089',
  getBlob: vi.fn(getBlob),
});
const image = (name: string) => screen.getByRole('img', { name });

afterEach(() => vi.unstubAllGlobals());

describe('HubImage', () => {
  it("is a plain image on the Hub's own page", () => {
    const http = { baseUrl: '', getBlob: vi.fn() };
    render(HubImage, { src: '/assets/icons/own.png', alt: 'Own', size: 40, http });

    expect(image('Own')).toHaveAttribute('src', '/assets/icons/own.png');
    expect(image('Own')).toHaveAttribute('loading', 'lazy');
    expect(http.getBlob).not.toHaveBeenCalled();
  });

  it('reads the image of another Hub while it is on screen, and lets it go after', async () => {
    const show = stubObserver();
    const http = hub(async () => png());
    render(HubImage, { src: '/assets/icons/far.png', alt: 'Far', size: 40, http });
    expect(http.getBlob).not.toHaveBeenCalled();

    show(true);
    const read = `data:image/png;base64,${btoa('png')}`;
    await waitFor(() => expect(image('Far')).toHaveAttribute('src', read));

    show(false);
    await waitFor(() => expect(image('Far')).not.toHaveAttribute('src', read));
  });

  it('tells that an image cannot be read, and shows its name', async () => {
    const onerror = vi.fn();
    const http = hub(() => Promise.reject(new Error('404')));
    render(HubImage, { src: '/assets/icons/gone.png', alt: 'Gone', size: 40, http, onerror });

    await waitFor(() => expect(onerror).toHaveBeenCalledOnce());
    expect(image('Gone')).not.toHaveAttribute('src');
  });
});
