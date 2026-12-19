// WebView fetch can reject a LAN request from the app's localhost origin.
// Use the Android transport from the outset. Never retry a command on failure.
export async function hubFetch(url, options = {}) {
  const cap = globalThis.Capacitor;
  const http = cap?.Plugins?.CapacitorHttp;
  if (!http || cap.getPlatform?.() !== 'android' || !url.startsWith('http://')) {
    return fetch(url, options);
  }
  const { method = 'GET', headers = {}, body, timeout = 12000, signal } = options;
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
      headers: body == null ? headers : { 'Content-Type': 'application/json', ...headers }, connectTimeout: timeout, readTimeout: timeout,
      disableRedirects: true, responseType: 'text'
    });
    const { status, data } = await Promise.race([request, deadline]);
    const text = typeof data === 'string' ? data : JSON.stringify(data ?? null);
    return new Response([204, 205, 304].includes(status) ? null : text, { status });
  } finally {
    signal?.removeEventListener('abort', cancel);
  }
}
