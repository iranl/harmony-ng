import { isRecord } from '../util/guards';
import type { HubHttpClient } from './http';

/** An uploaded icon (docs/API.md 1.8, `GET /api/custom-icons`). */
export interface CustomIcon {
  /** The stored file name, the value an activity or a device keeps as its icon. */
  filename: string;
  /** Where the Hub serves it, on its own origin (`/assets/icons/<file>`). */
  url: string;
  size: number;
}

export interface UploadedIcon {
  ok: boolean;
  filename: string;
  url: string;
  size: number;
}

/** The Hub's icon files: its stock icons when it holds the archive, then the uploaded ones. */
export async function getIconNames(http: Pick<HubHttpClient, 'get'>): Promise<string[]> {
  const names = await http.get<unknown>('/api/icons');
  return Array.isArray(names) ? names.filter((name) => typeof name === 'string') : [];
}

function customIcon(value: unknown): CustomIcon | null {
  if (!isRecord(value) || typeof value.filename !== 'string' || !value.filename) return null;
  return {
    filename: value.filename,
    url: typeof value.url === 'string' ? value.url : `/assets/icons/${value.filename}`,
    size: typeof value.size === 'number' ? value.size : 0,
  };
}

/** The Hub answers with the list itself; an `{icons}` object is read too. */
export async function getCustomIcons(http: Pick<HubHttpClient, 'get'>): Promise<CustomIcon[]> {
  const reply = await http.get<unknown>('/api/custom-icons');
  const icons = Array.isArray(reply)
    ? reply
    : isRecord(reply) && Array.isArray(reply.icons)
      ? reply.icons
      : [];
  return icons.map(customIcon).filter((icon) => icon !== null);
}

/**
 * Stores a PNG as `custom_<name>.png`. The remotes draw it once an activity or a device using it
 * is pushed to them. `png` is the image's base64, without a `data:` prefix.
 */
export function uploadCustomIcon(
  http: Pick<HubHttpClient, 'post'>,
  name: string,
  png: string,
): Promise<UploadedIcon> {
  return http.post<UploadedIcon>('/api/custom-icons', { name, image_base64: png });
}

export function deleteCustomIcon(
  http: Pick<HubHttpClient, 'request'>,
  filename: string,
): Promise<{ ok: boolean; deleted: string }> {
  return http.request(`/api/custom-icons?filename=${encodeURIComponent(filename)}`, {
    method: 'DELETE',
  });
}

/**
 * An `<svg>` element first, after white space, an XML declaration, comments and a DOCTYPE. A
 * comment ends at its first `-->` only: a lazy `[\s\S]*?` inside the repeated group would try
 * every split of a run of comments, which takes seconds when no `<svg>` follows.
 */
const SVG_START = /^(?:<\?xml[^>]*>|<!--(?:(?!-->)[\s\S])*-->|<!DOCTYPE[^>]*>|\s)*<svg[\s>/]/i;

/**
 * An image from another site, downloaded by the Hub (admin only): the page cannot read another
 * origin's image itself. Up to 20 s on the Hub, so the request waits a little longer. The Hub
 * labels every answer `image/png`; a browser reads an SVG only when its type says so.
 */
export async function fetchIconImage(
  http: Pick<HubHttpClient, 'getBlob'>,
  url: string,
): Promise<Blob> {
  const blob = await http.getBlob(`/api/custom-icons/proxy-fetch?url=${encodeURIComponent(url)}`, {
    headers: { Accept: 'image/*' },
    timeoutMs: 25000,
  });
  const start = await blob.slice(0, 1024).text();
  return SVG_START.test(start) ? new Blob([blob], { type: 'image/svg+xml' }) : blob;
}
