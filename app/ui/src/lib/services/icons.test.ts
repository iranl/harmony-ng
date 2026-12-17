import { describe, expect, it, vi } from 'vitest';
import {
  customIconsFixture,
  iconNamesFixture,
  uploadedIconFixture,
} from '../../test/fixtures/icons';
import { mockHubHttp } from '../../test/mock-hub-http';
import {
  deleteCustomIcon,
  fetchIconImage,
  getCustomIcons,
  getIconNames,
  uploadCustomIcon,
} from './icons';
import type { HubHttpClient } from './http';

describe('icon services', () => {
  it('lists the Hub’s icon files, leaving out anything that is not a name', async () => {
    const http = mockHubHttp(async () => [...iconNamesFixture, 7, null], vi.fn());

    expect(await getIconNames(http)).toEqual(iconNamesFixture);
    expect(http.get).toHaveBeenCalledWith('/api/icons');
  });

  it('reads an answer that is not a list as no icons', async () => {
    const http = mockHubHttp(async () => ({ error: 'no icons' }), vi.fn());

    expect(await getIconNames(http)).toEqual([]);
  });

  it('lists the uploaded icons with their address and size, skipping broken entries', async () => {
    const http = mockHubHttp(async () => [...customIconsFixture, { url: '/x' }], vi.fn());

    expect(await getCustomIcons(http)).toEqual([
      { filename: 'custom_kodi.png', url: '/assets/icons/custom_kodi.png', size: 1240 },
      { filename: 'activity_12.png', url: '/assets/icons/activity_12.png', size: 980 },
    ]);
  });

  it('reads the list inside an `icons` object too, and anything else as none', async () => {
    const answers: unknown[] = [{ ok: true, icons: customIconsFixture }, { ok: true }];
    const http = mockHubHttp(async () => answers.shift(), vi.fn());

    expect(await getCustomIcons(http)).toHaveLength(2);
    expect(await getCustomIcons(http)).toEqual([]);
  });

  it('gives an uploaded icon without an address the one the Hub serves it at', async () => {
    const http = mockHubHttp(async () => ({ ok: true, icons: [{ filename: 'a.png' }] }), vi.fn());

    expect(await getCustomIcons(http)).toEqual([
      { filename: 'a.png', url: '/assets/icons/a.png', size: 0 },
    ]);
  });

  it('uploads a PNG by name, which the Hub stores as custom_<name>.png', async () => {
    const http = mockHubHttp(vi.fn(), async () => uploadedIconFixture);

    expect(await uploadCustomIcon(http, 'living_lamp', 'iVBOR')).toEqual(uploadedIconFixture);
    expect(http.post).toHaveBeenCalledWith('/api/custom-icons', {
      name: 'living_lamp',
      image_base64: 'iVBOR',
    });
  });

  it('deletes an uploaded icon by its file name, escaped', async () => {
    const request = vi.fn(async () => ({ ok: true, deleted: 'custom_a b.png' }));

    await deleteCustomIcon({ request } as unknown as HubHttpClient, 'custom_a b.png');

    expect(request).toHaveBeenCalledWith('/api/custom-icons?filename=custom_a%20b.png', {
      method: 'DELETE',
    });
  });

  it.each([['<!DOCTYPE html><html><svg/></html>'], ['<?xml version="1.0"?><rss/>'], ['\x89PNG']])(
    'keeps the type of anything that is no SVG: %s',
    async (text) => {
      const answer = new Blob([text], { type: 'image/png' });
      const getBlob = async () => answer;
      expect(await fetchIconImage({ getBlob } as unknown as HubHttpClient, 'x')).toBe(answer);
    },
  );

  it('answers at once for a run of comments with no <svg> after it', async () => {
    // 146 comments fill the 1024 bytes read; a lazy comment pattern took seconds for 26.
    const answer = new Blob([`${'<!---->'.repeat(146)}x`], { type: 'image/png' });
    const getBlob = async () => answer;
    const start = performance.now();

    expect(await fetchIconImage({ getBlob } as unknown as HubHttpClient, 'x')).toBe(answer);
    expect(performance.now() - start).toBeLessThan(200);
  });

  it('has the Hub download an image from another site, waiting past its 20 s', async () => {
    const image = new Blob();
    const getBlob = vi.fn(async () => image);

    const file = await fetchIconImage(
      { getBlob } as unknown as HubHttpClient,
      'https://example.com/a.png?s=1&t=2',
    );

    expect(file).toBe(image);
    expect(getBlob).toHaveBeenCalledWith(
      '/api/custom-icons/proxy-fetch?url=https%3A%2F%2Fexample.com%2Fa.png%3Fs%3D1%26t%3D2',
      { headers: { Accept: 'image/*' }, timeoutMs: 25000 },
    );
  });

  it.each([
    ['<svg xmlns="http://www.w3.org/2000/svg"/>'],
    ['\uFEFF  <?xml version="1.0"?><svg/>'],
    [
      `<?xml version="1.0"?>\n<!-- Generator: ${'x'.repeat(240)} -->\n` +
        '<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "svg11.dtd">\n<svg viewBox="0 0 1 1"/>',
    ],
  ])('gives an SVG the Hub labels image/png its own type: %s', async (text) => {
    const answer = new Blob([text], { type: 'image/png' });
    const getBlob = vi.fn(async () => answer);

    const file = await fetchIconImage({ getBlob } as unknown as HubHttpClient, 'https://x/a.svg');

    expect(file.type).toBe('image/svg+xml');
    expect(file.size).toBe(answer.size);
  });
});
