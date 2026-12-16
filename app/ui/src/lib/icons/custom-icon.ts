/**
 * A custom icon made from any image (docs/UI_INVENTORY.md 18.04): resized in the page to a small
 * PNG, as the legacy UI does, so the Hub (16 KB at most) and the remotes take it.
 */

/** The Hub refuses a larger image (docs/API.md 1.8). */
export const CUSTOM_ICON_MAX_BYTES = 16 * 1024;

/** Tried in order: the first under the budget is kept (the legacy UI's sizes). */
const SIZES = [64, 48, 40] as const;
const BUDGET_BYTES = 12 * 1024;

/** The Hub keeps `custom_<name>.png` in a 64-byte file name. */
const NAME_MAX = 48;

/**
 * The name as the Hub stores it: lower case, letters, digits, `-` and `_`, without the `custom_`
 * the Hub adds (it adds none to a name that has it already).
 */
export function customIconName(text: string): string {
  return text
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9_-]/g, '_')
    .replace(/^(custom_)+/, '')
    .slice(0, NAME_MAX);
}

/** The file an upload with this name gives, the value an item then stores. */
export function customIconFile(name: string): string {
  return `custom_${name}.png`;
}

/** A name for an image from its file name or address: `https://x/y/Kodi Logo.svg?s=1` is `kodi_logo`. */
export function suggestedIconName(source: string): string {
  const file = (source.split(/[?#]/)[0].split('/').pop() ?? '').replace(/\.[^.]*$/, '');
  try {
    return customIconName(decodeURIComponent(file));
  } catch {
    return customIconName(file);
  }
}

/**
 * True for a dark, nearly grey drawing (a black logo): it would vanish on the remote's dark
 * screen, so it is offered white. RGBA pixels; transparent ones do not count.
 */
export function isDarkSilhouette(pixels: Uint8ClampedArray): boolean {
  let opaque = 0;
  let grey = 0;
  let luminance = 0;
  for (let i = 0; i < pixels.length; i += 4) {
    if (pixels[i + 3] <= 30) continue;
    const [r, g, b] = [pixels[i], pixels[i + 1], pixels[i + 2]];
    const max = Math.max(r, g, b);
    if (max === 0 || (max - Math.min(r, g, b)) / max < 0.25) grey++;
    luminance += 0.299 * r + 0.587 * g + 0.114 * b;
    opaque++;
  }
  return opaque >= 10 && grey / opaque > 0.85 && luminance / opaque < 110;
}

/** Every visible pixel white, its transparency kept: a white silhouette. */
export function whiten(pixels: Uint8ClampedArray): void {
  for (let i = 0; i < pixels.length; i += 4) {
    if (pixels[i + 3] > 15) pixels.fill(255, i, i + 3);
  }
}

export interface ResizedIcon {
  /** The PNG as a `data:` URL, for the preview. */
  dataUrl: string;
  /** Its base64, for the upload. */
  base64: string;
  size: number;
  bytes: number;
}

/** A file as a `data:` URL: the app's content policy lets images come from those, not `blob:`. */
function dataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result));
    reader.onerror = () => reject(reader.error ?? new DOMException('Unreadable file'));
    reader.readAsDataURL(blob);
  });
}

/**
 * An image file read by the browser, SVG included. Rejects with a DOMException when it is no
 * image the browser can read.
 */
export async function decodeImage(blob: Blob): Promise<HTMLImageElement> {
  const image = new Image();
  image.src = await dataUrl(blob);
  await image.decode();
  return image;
}

/** Its own size; a drawing without one (some SVG) fills the square. */
const extent = (image: HTMLImageElement, size: number) => ({
  width: image.naturalWidth || size,
  height: image.naturalHeight || size,
});

/** The image centred in a square of `size` pixels, its proportions kept. */
function draw(image: HTMLImageElement, size: number, invert: boolean): ResizedIcon {
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const context = canvas.getContext('2d');
  if (!context) throw new Error('No canvas');
  context.imageSmoothingQuality = 'high';
  const own = extent(image, size);
  const scale = Math.min(size / own.width, size / own.height);
  const width = Math.max(1, Math.round(own.width * scale));
  const height = Math.max(1, Math.round(own.height * scale));
  context.drawImage(image, (size - width) / 2, (size - height) / 2, width, height);
  if (invert) {
    const data = context.getImageData(0, 0, size, size);
    whiten(data.data);
    context.putImageData(data, 0, 0);
  }
  const dataUrl = canvas.toDataURL('image/png');
  const base64 = dataUrl.slice(dataUrl.indexOf(',') + 1);
  const padding = base64.endsWith('==') ? 2 : base64.endsWith('=') ? 1 : 0;
  return { dataUrl, base64, size, bytes: (base64.length / 4) * 3 - padding };
}

/** The largest of the legacy sizes that stays small; the smallest when none does. */
export function resizeIcon(image: HTMLImageElement, invert: boolean): ResizedIcon {
  let icon = draw(image, SIZES[0], invert);
  for (const size of SIZES.slice(1)) {
    if (icon.bytes <= BUDGET_BYTES) break;
    icon = draw(image, size, invert);
  }
  return icon;
}

/** Whether to offer a white silhouette, judged on the image at the largest size. */
export function suggestsInvert(image: HTMLImageElement): boolean {
  const size = SIZES[0];
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const context = canvas.getContext('2d');
  if (!context) return false;
  context.drawImage(image, 0, 0, size, size);
  return isDarkSilhouette(context.getImageData(0, 0, size, size).data);
}
