/** The Hub's HTTP port (docs/API.md 1), used when an address names none. */
export const HUB_PORT = 8089;

/**
 * The origin of a Hub address as a user types it: `192.168.1.20`, `hub.local:8089` or
 * `https://hub.example.com`. A bare host gets `http://` and port 8089; an address with a scheme
 * keeps its port, so a Hub behind a reverse proxy on 443 works. Null when it is not a plain
 * http(s) origin (a path, a query or a user name).
 */
export function normalizeHubUrl(address: string): string | null {
  const text = address.trim();
  if (!text) return null;
  const hasScheme = /^[a-z][a-z0-9+.-]*:\/\//i.test(text);
  let url: URL;
  try {
    url = new URL(hasScheme ? text : `http://${text}`);
  } catch {
    return null;
  }
  if (url.protocol !== 'http:' && url.protocol !== 'https:') return null;
  if (url.username || url.password || url.search || url.hash || url.pathname !== '/') return null;
  // URL drops the port that is the scheme's default (`hub:80` has no url.port): an address without
  // a scheme gets port 8089 only when it names none.
  const namesPort = /:\d+\/?$/.test(text);
  return !hasScheme && !namesPort ? `${url.origin}:${HUB_PORT}` : url.origin;
}
