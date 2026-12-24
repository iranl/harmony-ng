import type { HubHttpClient } from '../services/http';
import { uploadCustomIcon } from '../services/customIcons';
import {
  blobToDataUrl,
  isDarkSilhouette,
  loadImageElement,
  renderIconToPng,
  svgTextToDataUrl,
} from './customIconProcessor';
import { fetchIconAssetBlob, type OnlineIconItem } from './onlineCatalog';

/**
 * Reads a catalog image and makes the PNG the Hub keeps (issue #1115), as the icon picker does:
 * a brand logo (Simple Icons) in its brand colour, a dark logo without colour in white, the others
 * as they are, scaled down to the Hub's byte limit. Only the image read goes out: the app ships no pictures of its own.
 */
export async function catalogPicture(
  entry: OnlineIconItem,
  http: HubHttpClient,
  options: { allowProxy: boolean; maxBytes: number; signal?: AbortSignal },
): Promise<string> {
  const blob = await fetchIconAssetBlob(entry.url, http, {
    allowProxy: options.allowProxy,
    signal: options.signal,
  });
  const svg = blob.type.includes('svg') || /\.svg(?:$|\?)/i.test(entry.url);
  const source = svg ? svgTextToDataUrl(await blob.text(), entry.hex) : await blobToDataUrl(blob);
  const image = await loadImageElement(source);
  const brand = entry.source === 'simple-icons' && entry.hex !== undefined;
  return renderIconToPng(image, {
    mode: brand ? 'brand' : isDarkSilhouette(image) ? 'white' : 'original',
    tintHex: entry.hex,
    maxBytes: options.maxBytes,
  }).dataUrl;
}

/**
 * Uploads a picture as an item's own icon: `device_<id>.png` or `activity_<id>.png`, which the
 * Hub pushes to the remotes as it does every uploaded icon. Answers the file name to store.
 */
export async function uploadItemPicture(
  http: HubHttpClient,
  kind: 'device' | 'activity',
  id: string,
  dataUrl: string,
): Promise<string> {
  const reply = await uploadCustomIcon(http, { type: kind, id, image_base64: dataUrl });
  return reply.filename;
}
