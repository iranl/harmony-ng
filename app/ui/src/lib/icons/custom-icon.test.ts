import { afterEach, describe, expect, it, vi } from 'vitest';
import {
  customIconFile,
  customIconName,
  isDarkSilhouette,
  resizeIcon,
  suggestedIconName,
  suggestsInvert,
  whiten,
} from './custom-icon';

/** `count` RGBA pixels of one colour. */
const pixels = (count: number, [r, g, b, a]: readonly number[]) =>
  new Uint8ClampedArray(Array.from({ length: count }, () => [r, g, b, a]).flat());

/**
 * Canvases whose PNG holds `bytesAt(size)` bytes, recording what is drawn: jsdom draws nothing.
 * `pixel` is what every pixel reads back.
 */
function fakeCanvases(bytesAt: (size: number) => number, pixel = [0, 0, 0, 255]) {
  const drawn: { size: number; at: number[]; whitened: boolean }[] = [];
  const create = document.createElement.bind(document);
  vi.spyOn(document, 'createElement').mockImplementation((tag: string) => {
    if (tag !== 'canvas') return create(tag);
    const canvas = { width: 0, height: 0 } as HTMLCanvasElement;
    const record = { size: 0, at: [] as number[], whitened: false };
    const context = {
      drawImage: (_image: unknown, ...at: number[]) => {
        record.size = canvas.width;
        record.at = at;
        drawn.push(record);
      },
      getImageData: () => ({ data: pixels(canvas.width * canvas.width, pixel) }),
      putImageData: (data: { data: Uint8ClampedArray }) => (record.whitened = data.data[0] === 255),
    };
    canvas.getContext = (() => context) as unknown as HTMLCanvasElement['getContext'];
    canvas.toDataURL = () => `data:image/png;base64,${'A'.repeat((bytesAt(canvas.width) / 3) * 4)}`;
    return canvas;
  });
  return drawn;
}

const image = (width: number, height: number) =>
  ({ naturalWidth: width, naturalHeight: height }) as HTMLImageElement;

afterEach(() => vi.restoreAllMocks());

describe('custom icon', () => {
  it('names an icon as the Hub stores it', () => {
    expect(customIconName('  My Kodi Box! ')).toBe('my_kodi_box_');
    expect(customIconName('custom_lamp')).toBe('lamp');
    // The Hub adds no second prefix: "Custom lamp" is stored as custom_lamp.png.
    expect(customIconName('Custom lamp')).toBe('lamp');
    expect(customIconName('custom.custom_lamp')).toBe('lamp');
    // A name typed with a dot keeps what follows it.
    expect(customIconName('kodi.box')).toBe('kodi_box');
    expect(customIconName('a'.repeat(80))).toHaveLength(48);
    expect(customIconFile('lamp')).toBe('custom_lamp.png');
  });

  it('suggests a name from a file or an address, its query and extension left out', () => {
    expect(suggestedIconName('Living Lamp.png')).toBe('living_lamp');
    expect(suggestedIconName('https://example.com/logos/Kodi%20Logo.svg?size=2#x')).toBe(
      'kodi_logo',
    );
    expect(suggestedIconName('https://example.com/bad%E0.png')).toBe('bad_e0');
    expect(suggestedIconName('https://example.com/')).toBe('');
  });

  it('tells a dark grey drawing, which the dark remote screen would hide', () => {
    expect(isDarkSilhouette(pixels(64, [20, 20, 25, 255]))).toBe(true);
    // Colourful, light, or almost nothing visible: kept as it is.
    expect(isDarkSilhouette(pixels(64, [200, 20, 20, 255]))).toBe(false);
    expect(isDarkSilhouette(pixels(64, [230, 230, 230, 255]))).toBe(false);
    expect(isDarkSilhouette(pixels(9, [0, 0, 0, 255]))).toBe(false);
    // Transparent pixels do not count.
    const mostlyClear = new Uint8ClampedArray([
      ...pixels(20, [0, 0, 0, 255]),
      ...pixels(200, [250, 0, 0, 10]),
    ]);
    expect(isDarkSilhouette(mostlyClear)).toBe(true);
  });

  it('makes every visible pixel white and keeps the transparency', () => {
    const data = new Uint8ClampedArray([10, 20, 30, 255, 10, 20, 30, 15, 200, 0, 0, 16]);

    whiten(data);

    expect([...data]).toEqual([255, 255, 255, 255, 10, 20, 30, 15, 255, 255, 255, 16]);
  });

  it('keeps 64 px when the PNG is small, centred and in proportion', () => {
    const drawn = fakeCanvases(() => 3000);

    const icon = resizeIcon(image(200, 100), false);

    expect(icon).toMatchObject({ size: 64, bytes: 3000 });
    expect(icon.dataUrl.startsWith('data:image/png;base64,')).toBe(true);
    expect(icon.base64).not.toContain(',');
    expect(drawn).toEqual([{ size: 64, at: [0, 16, 64, 32], whitened: false }]);
  });

  it('steps down to 48 then 40 px while the PNG stays over 12 KB', () => {
    const big = { 64: 15000, 48: 13000, 40: 9000 } as Record<number, number>;
    const drawn = fakeCanvases((size) => big[size]);

    expect(resizeIcon(image(10, 10), true)).toMatchObject({ size: 40, bytes: 9000 });
    expect(drawn.map((each) => each.size)).toEqual([64, 48, 40]);
    expect(drawn.every((each) => each.whitened)).toBe(true);
  });

  it('stops at 48 px once it fits, and fills the square with a drawing of no size', () => {
    const drawn = fakeCanvases((size) => (size === 64 ? 20000 : 6000));

    expect(resizeIcon(image(0, 0), false)).toMatchObject({ size: 48 });
    expect(drawn[1].at).toEqual([0, 0, 48, 48]);
  });

  it('offers the white silhouette for a dark drawing only', () => {
    fakeCanvases(() => 1000);
    expect(suggestsInvert(image(32, 32))).toBe(true);

    vi.restoreAllMocks();
    fakeCanvases(() => 1000, [240, 240, 240, 255]);
    expect(suggestsInvert(image(32, 32))).toBe(false);
  });
});
