/**
 * Browser-side image conversion and optimization for Harmony Hub custom icons.
 * Produces compact PNG `data:` URLs (CSP-safe with `img-src 'self' data:`) scaled down
 * adaptively (64 → 48 → 40 px) to stay within the Hub's per-icon byte limit.
 */

export type IconRenderMode = 'original' | 'brand' | 'white';

export interface RenderIconOptions {
  /** Rendering mode: original pixels, tinted brand hex, or white silhouette. */
  mode?: IconRenderMode;
  /** Brand hex colour used when `mode === 'brand'` (e.g. `#E50914` or `E50914`). */
  tintHex?: string;
  /** Padding inside the square canvas in pixels (at 64×64 base size). */
  padding?: number;
  /** Target maximum PNG byte size (defaults to 16 KB flash limit). */
  maxBytes?: number;
}

export interface RenderedIcon {
  readonly dataUrl: string;
  readonly width: number;
  readonly height: number;
  readonly approxBytes: number;
  readonly downsized: boolean;
}

const DEFAULT_MAX_BYTES = 16 * 1024;
const SIZE_STEPS = [64, 48, 40, 32] as const;

/** Normalizes a hex string to `#rrggbb`, returning `null` if invalid. */
export function normalizeHexColor(input: string | undefined): string | null {
  if (!input) return null;
  const trimmed = input.trim().replace(/^#/, '');
  if (/^[0-9a-fA-F]{3}$/.test(trimmed)) {
    const [r, g, b] = trimmed.split('');
    return `#${r}${r}${g}${g}${b}${b}`.toLowerCase();
  }
  if (/^[0-9a-fA-F]{6}$/.test(trimmed)) {
    return `#${trimmed.toLowerCase()}`;
  }
  return null;
}

/**
 * Sanitizes an icon name for Hub storage and RF push compatibility (`A-Z a-z 0-9 _ -`).
 * Pass `maxLength = 19` when generating an RF push `id` (docs/API.md 7).
 */
export function sanitizeIconName(raw: string, maxLength = 32): string {
  const cleaned = raw
    .trim()
    .replace(/\.[^/.]+$/, '')
    .replace(/^custom_/i, '')
    .toLowerCase()
    .replace(/[^a-z0-9_-]+/g, '_')
    .replace(/^_+|_+$/g, '')
    .replace(/_+/g, '_');
  const sliced = cleaned.slice(0, maxLength).replace(/_+$/g, '');
  return sliced || 'icon';
}

/** Estimates the decoded byte length of a base64 `data:` URL. */
export function estimateDataUrlBytes(dataUrl: string): number {
  const comma = dataUrl.indexOf(',');
  if (comma === -1) return 0;
  const b64 = dataUrl.slice(comma + 1);
  let padding = 0;
  if (b64.endsWith('==')) padding = 2;
  else if (b64.endsWith('=')) padding = 1;
  return Math.max(0, Math.floor((b64.length * 3) / 4) - padding);
}

/** Converts a Blob to a `data:` URL using FileReader. */
export function blobToDataUrl(blob: Blob): Promise<string> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => {
      if (typeof reader.result === 'string') resolve(reader.result);
      else reject(new Error('Failed to read image data'));
    };
    reader.onerror = () => reject(reader.error ?? new Error('Failed to read image data'));
    reader.readAsDataURL(blob);
  });
}

/** Converts an SVG string into a `data:image/svg+xml;base64,...` URL (never injected as HTML). */
export function svgTextToDataUrl(svgText: string, fillHex?: string): string {
  let processed = svgText.trim();
  const normalized = normalizeHexColor(fillHex);
  if (normalized) {
    if (/<svg\b[^>]*\bfill=/i.test(processed)) {
      processed = processed.replace(/(<svg\b[^>]*\bfill=)(["'])[^"']*\2/i, `$1"${normalized}"`);
    } else {
      processed = processed.replace(/<svg\b/i, `<svg fill="${normalized}"`);
    }
  }
  const bytes = new TextEncoder().encode(processed);
  let binary = '';
  for (let i = 0; i < bytes.length; i += 1) {
    binary += String.fromCharCode(bytes[i]);
  }
  return `data:image/svg+xml;base64,${btoa(binary)}`;
}

/**
 * Returns true when visible pixels in the canvas are predominantly dark/monochrome,
 * matching the heuristic used by the legacy client to suggest white silhouette mode.
 */
export function analyzeIsDarkSilhouette(
  ctx: CanvasRenderingContext2D,
  width: number,
  height: number,
): boolean {
  const { data } = ctx.getImageData(0, 0, width, height);
  let visible = 0;
  let dark = 0;
  let colorful = 0;
  for (let i = 0; i < data.length; i += 4) {
    const alpha = data[i + 3];
    if (alpha < 32) continue;
    visible += 1;
    const r = data[i];
    const g = data[i + 1];
    const b = data[i + 2];
    const luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    const max = Math.max(r, g, b);
    const min = Math.min(r, g, b);
    if (max - min > 30) colorful += 1;
    if (luma < 72) dark += 1;
  }
  if (visible === 0) return false;
  return colorful / visible < 0.12 && dark / visible > 0.7;
}

/** Whether an image is a dark logo without colour, which a dark screen would hide. */
export function isDarkSilhouette(img: HTMLImageElement): boolean {
  try {
    const canvas = document.createElement('canvas');
    canvas.width = 64;
    canvas.height = 64;
    const ctx = canvas.getContext('2d');
    if (!ctx) return false;
    ctx.drawImage(img, 0, 0, 64, 64);
    return analyzeIsDarkSilhouette(ctx, 64, 64);
  } catch {
    return false; // The canvas cannot be read back.
  }
}

/** Loads an image element from a `data:` URL. */
export function loadImageElement(src: string): Promise<HTMLImageElement> {
  return new Promise((resolve, reject) => {
    const img = new Image();
    img.onload = () => resolve(img);
    img.onerror = () => reject(new Error('Could not decode image'));
    img.src = src;
  });
}

function drawAtSize(
  canvas: HTMLCanvasElement,
  img: HTMLImageElement,
  size: number,
  mode: IconRenderMode,
  tintHex: string | null,
  basePadding: number,
): { dataUrl: string; approxBytes: number } {
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  if (!ctx) throw new Error('Canvas 2D context unavailable');

  ctx.clearRect(0, 0, size, size);
  const pad = Math.round((basePadding * size) / 64);
  const avail = Math.max(1, size - pad * 2);
  const natW = img.naturalWidth || img.width || size;
  const natH = img.naturalHeight || img.height || size;
  const scale = Math.min(avail / natW, avail / natH);
  const drawW = Math.max(1, Math.round(natW * scale));
  const drawH = Math.max(1, Math.round(natH * scale));
  const x = Math.round((size - drawW) / 2);
  const y = Math.round((size - drawH) / 2);

  ctx.drawImage(img, x, y, drawW, drawH);

  if (mode === 'white' || (mode === 'brand' && tintHex)) {
    const fill = mode === 'white' ? '#ffffff' : (tintHex ?? '#ffffff');
    ctx.globalCompositeOperation = 'source-in';
    ctx.fillStyle = fill;
    ctx.fillRect(0, 0, size, size);
    ctx.globalCompositeOperation = 'source-over';
  }

  const dataUrl = canvas.toDataURL('image/png');
  return { dataUrl, approxBytes: estimateDataUrlBytes(dataUrl) };
}

/**
 * Renders an image onto a square transparent PNG canvas, stepping down from 64×64
 * to 48×48, 40×40, or 32×32 if needed to stay under `maxBytes`.
 */
export function renderIconToPng(
  img: HTMLImageElement,
  options: RenderIconOptions = {},
): RenderedIcon {
  const mode = options.mode ?? 'original';
  const tintHex = normalizeHexColor(options.tintHex);
  const padding = options.padding ?? 3;
  const maxBytes = options.maxBytes ?? DEFAULT_MAX_BYTES;
  const canvas = document.createElement('canvas');

  let last: { dataUrl: string; approxBytes: number; size: number } | null = null;
  for (const size of SIZE_STEPS) {
    const result = drawAtSize(canvas, img, size, mode, tintHex, padding);
    last = { ...result, size };
    if (result.approxBytes <= maxBytes) {
      return {
        dataUrl: result.dataUrl,
        width: size,
        height: size,
        approxBytes: result.approxBytes,
        downsized: size < SIZE_STEPS[0],
      };
    }
  }

  return {
    dataUrl: last!.dataUrl,
    width: last!.size,
    height: last!.size,
    approxBytes: last!.approxBytes,
    downsized: true,
  };
}
