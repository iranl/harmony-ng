// The legacy client supplies http:// and ws:// itself. Never downgrade HTTPS.
export function parseHubAddress(input, portField) {
  const match = /^(?:http:\/\/)?(\[[\da-f:.]+\]|[a-z0-9._-]+)(?::(\d+))?\/?$/i.exec(input.trim());
  if (!match) return null;
  const raw = match[2] ?? (String(portField ?? '').trim() || '8089');
  const port = Number(raw);
  if (!/^\d+$/.test(raw) || port < 1 || port > 65535) return null;
  try {
    const host = new URL('http://' + match[1]).hostname;
    if (!host || host === 'localhost' || host.startsWith('127.') || host === '[::1]') return null;
    return { host, port };
  } catch {
    return null;
  }
}
