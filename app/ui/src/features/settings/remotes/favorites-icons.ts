import {
  analyzeIsDarkSilhouette,
  blobToDataUrl,
  loadImageElement,
  renderIconToPng,
  svgTextToDataUrl,
  type IconRenderMode,
} from '../../../lib/icons/customIconProcessor';
import { fetchIconAssetBlob, type OnlineIconItem } from '../../../lib/icons/onlineCatalog';
import type { HubHttpClient } from '../../../lib/services/http';

/**
 * A catalog icon as the PNG `data:` address a custom icon upload takes (docs/API.md 1.8), drawn as
 * the icon picker draws it: a brand icon in its colour, a dark single-colour logo in white (it
 * would vanish on the remote's dark screen), any other picture as it is. The picture comes
 * straight from its site, else through the Hub's proxy when `allowProxy` (admin).
 */
export async function catalogIconPng(
  item: OnlineIconItem,
  http: HubHttpClient,
  allowProxy: boolean,
): Promise<string> {
  const blob = await fetchIconAssetBlob(item.url, http, { allowProxy });
  const svg = blob.type.includes('svg') || /\.svg(?:$|\?)/i.test(item.url);
  const dataUrl = svg ? svgTextToDataUrl(await blob.text(), item.hex) : await blobToDataUrl(blob);
  const image = await loadImageElement(dataUrl);
  let mode: IconRenderMode = 'original';
  if (item.source === 'simple-icons' && item.hex) {
    mode = 'brand';
  } else {
    const canvas = document.createElement('canvas');
    canvas.width = canvas.height = 64;
    const context = canvas.getContext('2d');
    if (context) {
      context.drawImage(image, 0, 0, 64, 64);
      if (analyzeIsDarkSilhouette(context, 64, 64)) mode = 'white';
    }
  }
  return renderIconToPng(image, { mode, tintHex: item.hex }).dataUrl;
}
