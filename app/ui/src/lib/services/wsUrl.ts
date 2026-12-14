import { isHubDestination } from './hubAddress';

function currentLocation(): { protocol: string; host: string } | null {
  return typeof location === 'undefined' ? null : location;
}

/** `http://host:8089` becomes `ws://host:8089/ws`; an empty base uses the page's own origin. */
export function webSocketUrlFromBase(
  baseUrl: string,
  pageLocation: { protocol: string; host: string } | null = currentLocation(),
): string {
  if (!baseUrl) {
    if (!pageLocation?.host) return '';
    const scheme = pageLocation.protocol === 'https:' ? 'wss:' : 'ws:';
    const url = `${scheme}//${pageLocation.host}/ws`;
    return isHubDestination(url) ? url : '';
  }
  try {
    if (!isHubDestination(baseUrl)) return '';
    const url = new URL(baseUrl);
    url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
    url.pathname = '/ws';
    url.search = '';
    url.hash = '';
    return url.toString();
  } catch {
    return '';
  }
}

/** The Hub cannot receive headers on a browser socket, so the token rides in the query (API.md 11.4). */
export function withToken(url: string, token: string | null | undefined): string {
  if (!url || !isHubDestination(url)) return '';
  if (!token) return url;
  const clean = token.replace(/^Bearer\s+/i, '');
  const separator = url.includes('?') ? '&' : '?';
  return `${url}${separator}token=${encodeURIComponent(clean)}`;
}
