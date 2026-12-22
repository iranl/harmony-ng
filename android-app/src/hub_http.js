// WebView fetch can reject a LAN request from the app's localhost origin.
// Use the Android transport from the outset. Never retry a command on failure.
export async function hubFetch(url, options = {}) {
  const cap = globalThis.Capacitor;
  const http = cap?.Plugins?.CapacitorHttp;
  if (!http || cap.getPlatform?.() !== 'android' || !url.startsWith('http://')) {
    return fetch(url, options);
  }
  const { method = 'GET', headers = {}, body, signal, responseType = 'text' } = options;
  const timeout = options.timeout || 12000;
  const requestHeaders = new Headers(headers);
  if (body != null && !requestHeaders.has('Content-Type')) {
    requestHeaders.set('Content-Type', 'application/json');
  }
  const abortError = () => new DOMException('Hub request timed out', 'AbortError');
  if (signal?.aborted) throw abortError();
  let cancel;
  const deadline = new Promise((_, reject) => {
    cancel = () => reject(abortError());
    signal?.addEventListener('abort', cancel, { once: true });
  });
  try {
    const request = http.request({
      method, url, data: body,
      headers: Object.fromEntries(requestHeaders),
      connectTimeout: timeout, readTimeout: timeout,
      disableRedirects: true, responseType
    });
    const { status, data, headers: responseHeaders } = await Promise.race([request, deadline]);
    const init = { status, headers: responseHeaders };
    if ([204, 205, 304].includes(status)) return new Response(null, init);
    // Capacitor encodes binary successes as base64, but returns errors as text or JSON.
    if (responseType === 'arraybuffer' && status >= 200 && status < 300) {
      const bytes = Uint8Array.from(atob(data), c => c.charCodeAt(0));
      return new Response(bytes, init);
    }
    return new Response(typeof data === 'string' ? data : JSON.stringify(data ?? null), init);
  } finally {
    signal?.removeEventListener('abort', cancel);
  }
}
