import { afterEach, describe, expect, it, vi } from 'vitest';
import { HubError, HubHttpClient } from './http';

interface Recorded {
  url: string;
  init: RequestInit;
}

function hubResponse(
  body: string,
  status = 200,
  contentType: string | null = 'application/json',
): Response {
  return {
    ok: status >= 200 && status < 300,
    status,
    headers: { get: (name: string) => (name === 'content-type' ? contentType : null) },
    text: async () => body,
  } as Response;
}

function recordingFetch(recorded: Recorded[], body = '{"ok":true}', status = 200) {
  return vi.fn(async (url: string, init: RequestInit) => {
    recorded.push({ url, init });
    return hubResponse(body, status);
  });
}

afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
});

describe('HubHttpClient', () => {
  it('joins the base URL, sends the bearer token and serialises a JSON body', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({
      baseUrl: 'http://hub.example:8089/',
      token: 'pat_test',
      fetch: recordingFetch(calls),
    });

    const result = await client.post<{ ok: boolean }>('/api/device-delete', {
      deviceId: '2001',
    });

    expect(result).toEqual({ ok: true });
    expect(calls).toHaveLength(1);
    expect(calls[0].url).toBe('http://hub.example:8089/api/device-delete');
    expect(calls[0].init.method).toBe('POST');
    expect(calls[0].init.body).toBe('{"deviceId":"2001"}');
    const headers = new Headers(calls[0].init.headers);
    expect(headers.get('Authorization')).toBe('Bearer pat_test');
    expect(headers.get('Content-Type')).toBe('application/json');
    expect(headers.get('Accept')).toBe('application/json');
  });

  it.each(['content-type', 'Content-Type', 'CONTENT-TYPE'])(
    'preserves an explicit %s without duplicate defaults',
    async (header) => {
      const calls: Recorded[] = [];
      const client = new HubHttpClient({ token: 'pat_test', fetch: recordingFetch(calls) });

      await client.post('/api/status', 'payload', {
        headers: { [header]: 'text/plain', accept: 'text/plain', authorization: 'Bearer old' },
      });

      const headers = new Headers(calls[0].init.headers);
      expect(headers.get('Content-Type')).toBe('text/plain');
      expect(headers.get('Accept')).toBe('text/plain');
      expect(headers.get('Authorization')).toBe('Bearer pat_test');
      expect(calls[0].init.body).toBe('payload');
    },
  );

  it('lets a request outlive the page only when asked', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({ fetch: recordingFetch(calls) });

    await client.post('/api/ir-send', {}, { keepalive: true });
    await client.post('/api/ir-send', {});

    expect(calls.map(({ init }) => init.keepalive)).toEqual([true, undefined]);
  });

  it('keeps the same origin when no base URL is configured', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({ fetch: recordingFetch(calls) });

    await client.get('/api/status');

    expect(calls[0].url).toBe('/api/status');
  });

  it('accepts a token that already carries the Bearer prefix', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({
      token: 'Bearer pat_test',
      fetch: recordingFetch(calls),
    });

    await client.get('/api/status');

    const headers = new Headers(calls[0].init.headers);
    expect(headers.get('Authorization')).toBe('Bearer pat_test');
  });

  it('normalises a 401, names it unauthorized and calls the hook', async () => {
    const onUnauthorized = vi.fn();
    const client = new HubHttpClient({
      onUnauthorized,
      fetch: async () => hubResponse('{"ok":false,"error":"Unauthorized"}', 401),
    });

    await expect(client.get('/api/status')).rejects.toMatchObject({
      name: 'HubError',
      kind: 'unauthorized',
      status: 401,
      message: 'Unauthorized',
    });
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });

  it('keeps the unauthorized error when the hook throws and reports the hook failure', async () => {
    const hookError = new Error('hook failed');
    const reported: unknown[] = [];
    vi.spyOn(globalThis, 'queueMicrotask').mockImplementation((callback) => {
      try {
        callback();
      } catch (error) {
        reported.push(error);
      }
    });
    const onUnauthorized = vi.fn(() => {
      throw hookError;
    });
    const client = new HubHttpClient({
      onUnauthorized,
      fetch: async () => hubResponse('{"ok":false,"error":"Unauthorized"}', 401),
    });

    await expect(client.get('/api/status')).rejects.toMatchObject({
      kind: 'unauthorized',
      status: 401,
    });
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
    expect(reported).toEqual([hookError]);
  });

  it('normalises a 500 with the error text the Hub sent', async () => {
    const client = new HubHttpClient({
      fetch: async () =>
        hubResponse('{"ok":false,"error":"devices.json could not be written"}', 500),
    });

    const error = await client.get('/api/inventory').catch((reason: unknown) => reason);

    expect(error).toBeInstanceOf(HubError);
    expect(error).toMatchObject({
      kind: 'http',
      status: 500,
      message: 'devices.json could not be written',
    });
  });

  it('treats an invalid body with a JSON content type as a parse error', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('<html>proxy login</html>', 200, 'application/json'),
    });

    await expect(client.get('/api/status')).rejects.toMatchObject({
      kind: 'parse',
      status: 200,
    });
  });

  it('resolves a non-JSON 200 body as text', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('ssid=home\n', 200, 'text/plain; charset=utf-8'),
    });

    await expect(client.get<string>('/export/network')).resolves.toBe('ssid=home\n');
  });

  it.each([
    ['{"ok":true}', { ok: true }],
    ['null', null],
    ['false', false],
    ['0', 0],
    ['ssid=home\n', 'ssid=home\n'],
    ['{invalid', '{invalid'],
    ['', undefined],
  ])('handles a response without Content-Type: %s', async (body, expected) => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse(body, 200, null),
    });

    await expect(client.get('/api/status')).resolves.toEqual(expected);
  });

  it('preserves JSON-looking text with an explicit text content type', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('{"ok":true}', 200, 'text/plain'),
    });

    await expect(client.get('/export/network')).resolves.toBe('{"ok":true}');
  });

  it('keeps a 500 with an HTML body an http error, not a parse error', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('<html>gateway error</html>', 500),
    });

    await expect(client.get('/api/status')).rejects.toMatchObject({
      kind: 'http',
      status: 500,
      message: 'HTTP 500',
    });
  });

  it('returns undefined for an empty 200 body', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('', 200),
    });

    await expect(client.get('/api/activity-start')).resolves.toBeUndefined();
  });

  it('turns the timeout into a timeout error', async () => {
    vi.useFakeTimers();
    const client = new HubHttpClient({
      timeoutMs: 50,
      fetch: (_url, init) =>
        new Promise((_resolve, reject) => {
          init.signal?.addEventListener('abort', () => {
            reject(new DOMException('Aborted', 'AbortError'));
          });
        }),
    });

    const assertion = expect(client.get('/api/status')).rejects.toMatchObject({
      kind: 'timeout',
      status: null,
    });
    await vi.advanceTimersByTimeAsync(50);
    await assertion;
  });

  it('lets one request wait longer than the client default', async () => {
    vi.useFakeTimers();
    const client = new HubHttpClient({
      timeoutMs: 50,
      // Answers after 100 ms, unless the request is aborted first, as fetch does.
      fetch: (_url, init) =>
        new Promise((resolve, reject) => {
          const timer = setTimeout(() => resolve(hubResponse('{"ok":true}')), 100);
          init.signal?.addEventListener('abort', () => {
            clearTimeout(timer);
            reject(new DOMException('Aborted', 'AbortError'));
          });
        }),
    });

    const answer = client.get('/api/status', { timeoutMs: 200 });
    const settled = expect(answer).resolves.toEqual({ ok: true });
    await vi.advanceTimersByTimeAsync(100);
    await settled;
  });

  it('reports caller cancellation as a cancelled request', async () => {
    const controller = new AbortController();
    const client = new HubHttpClient({
      fetch: (_url, init) =>
        new Promise((_resolve, reject) => {
          init.signal?.addEventListener('abort', () => {
            reject(new DOMException('Aborted', 'AbortError'));
          });
        }),
    });

    const assertion = expect(
      client.get('/api/status', { signal: controller.signal }),
    ).rejects.toMatchObject({
      kind: 'network',
      cancelled: true,
      message: 'Request cancelled',
    });
    controller.abort();
    await assertion;
  });

  it('does not call fetch for an already cancelled request', async () => {
    const fetchMock = vi.fn();
    const controller = new AbortController();
    controller.abort();
    const client = new HubHttpClient({ fetch: fetchMock });

    await expect(client.get('/api/status', { signal: controller.signal })).rejects.toMatchObject({
      cancelled: true,
    });
    expect(fetchMock).not.toHaveBeenCalled();
  });

  it('normalises a network failure', async () => {
    const client = new HubHttpClient({
      fetch: async () => {
        throw new TypeError('Failed to fetch');
      },
    });

    await expect(client.get('/api/status')).rejects.toMatchObject({
      kind: 'network',
      message: 'Cannot reach the Hub',
    });
  });

  it('lets a request outlive the page when asked', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({ fetch: recordingFetch(calls) });

    await client.post('/api/ir-capture', { enabled: false }, { keepalive: true });
    await client.post('/api/ir-capture', { enabled: false });

    expect(calls.map(({ init }) => init.keepalive)).toEqual([true, undefined]);
  });

  it('checks /health without credentials and reports a reachable Hub', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({
      baseUrl: 'http://hub.example:8089',
      token: 'pat_test',
      fetch: recordingFetch(calls, '{"status":"ok","service":"hub_daemon","version":"2.4.2"}'),
    });

    await expect(client.checkHealth()).resolves.toBe(true);
    const headers = new Headers(calls[0].init.headers);
    expect(calls[0].url).toBe('http://hub.example:8089/health');
    expect(headers.get('Authorization')).toBeNull();
  });

  it('reports a status reply from another service as unreachable', async () => {
    const client = new HubHttpClient({
      fetch: async () => hubResponse('{"status":"ok","service":"other"}'),
    });

    await expect(client.checkHealth()).resolves.toBe(false);
  });

  it('reports an unreachable Hub when the health probe throws', async () => {
    const client = new HubHttpClient({
      fetch: async () => {
        throw new TypeError('Failed to fetch');
      },
    });

    await expect(client.checkHealth()).resolves.toBe(false);
  });

  it('refuses HTTP redirects on Hub requests', async () => {
    const calls: Recorded[] = [];
    const client = new HubHttpClient({ fetch: recordingFetch(calls) });

    await client.get('/api/status');
    expect(calls[0].init.redirect).toBe('error');
  });

  it('clears the bearer token when changing Hub origins without firing listeners', () => {
    const listener = vi.fn();
    const client = new HubHttpClient({ baseUrl: 'http://hub-a:8089', token: 'pat_a' });
    client.onTokenChange(listener);

    client.setBaseUrl('http://hub-a:8089/');
    expect(client.token).toBe('Bearer pat_a');
    expect(listener).not.toHaveBeenCalled();

    client.setBaseUrl('http://hub-b:8089');
    expect(client.baseUrl).toBe('http://hub-b:8089');
    expect(client.token).toBeNull();
    expect(listener).not.toHaveBeenCalled();
  });

  it('switches Hub origin and token atomically with selectHub, including open Hubs', () => {
    const listener = vi.fn();
    const client = new HubHttpClient({ baseUrl: 'http://hub-a:8089', token: 'pat_a' });
    client.onTokenChange(listener);

    client.selectHub('http://hub-b:8089', 'pat_b');
    expect(client.baseUrl).toBe('http://hub-b:8089');
    expect(client.token).toBe('Bearer pat_b');
    expect(listener).toHaveBeenLastCalledWith('Bearer pat_b');

    client.selectHub('http://hub-c:8089', null);
    expect(client.baseUrl).toBe('http://hub-c:8089');
    expect(client.token).toBeNull();
    expect(listener).toHaveBeenLastCalledWith(null);
    expect(listener).toHaveBeenCalledTimes(2);
  });
});

describe('late authentication responses', () => {
  it.each(['hub', 'token', 'round-trip'] as const)(
    'does not invoke the auth hook after a %s change',
    async (change) => {
      let answer: (response: Response) => void = () => {};
      const onUnauthorized = vi.fn();
      const http = new HubHttpClient({
        baseUrl: 'http://hub-a',
        token: 'token-a',
        onUnauthorized,
        fetch: () =>
          new Promise<Response>((resolve) => {
            answer = resolve;
          }),
      });
      const reply = http.get('/api/auth/me');
      if (change === 'token') http.setToken('token-b');
      else {
        http.setBaseUrl('http://hub-b');
        if (change === 'round-trip') http.setBaseUrl('http://hub-a');
      }
      answer(hubResponse('{}', 401));
      await expect(reply).rejects.toMatchObject({ kind: 'unauthorized' });
      expect(onUnauthorized).not.toHaveBeenCalled();
    },
  );

  it('still invokes the auth hook when setters keep the same context', async () => {
    let answer: (response: Response) => void = () => {};
    const onUnauthorized = vi.fn();
    const http = new HubHttpClient({
      baseUrl: 'http://hub-a',
      token: 'token-a',
      onUnauthorized,
      fetch: () =>
        new Promise<Response>((resolve) => {
          answer = resolve;
        }),
    });
    const reply = http.get('/api/auth/me');
    http.setBaseUrl('http://hub-a/');
    http.setToken('Bearer token-a');
    answer(hubResponse('{}', 401));
    await expect(reply).rejects.toMatchObject({ kind: 'unauthorized' });
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });

  describe('getBlob', () => {
    const image = new Blob([new Uint8Array([0x89, 0x50, 0x4e, 0x47])], { type: 'image/png' });
    const blobResponse = (body: Blob, status = 200) =>
      ({ ok: status >= 200 && status < 300, status, blob: async () => body }) as Response;

    it('returns the file the Hub sends, with the token and the accept header asked for', async () => {
      const fetch = vi.fn(async () => blobResponse(image));
      const client = new HubHttpClient({ token: 'pat_test', fetch });

      const file = await client.getBlob('/api/custom-icons/proxy-fetch?url=x', {
        headers: { Accept: 'image/*' },
      });

      expect(file).toBe(image);
      const [, init] = fetch.mock.calls[0] as unknown as [string, RequestInit];
      expect(init.method).toBe('GET');
      expect(new Headers(init.headers).get('Accept')).toBe('image/*');
      expect(new Headers(init.headers).get('Authorization')).toBe('Bearer pat_test');
    });

    it('fails a refused download with the error the Hub sent', async () => {
      const client = new HubHttpClient({
        fetch: async () => blobResponse(new Blob(['{"ok":false,"error":"Download failed"}']), 502),
      });

      await expect(client.getBlob('/api/custom-icons/proxy-fetch')).rejects.toMatchObject({
        kind: 'http',
        status: 502,
        message: 'Download failed',
      });
    });

    it('names a 401 unauthorized and calls the hook, as a JSON request does', async () => {
      const onUnauthorized = vi.fn();
      const client = new HubHttpClient({
        onUnauthorized,
        fetch: async () => blobResponse(new Blob(['Unauthorized']), 401),
      });

      await expect(client.getBlob('/api/custom-icons/proxy-fetch')).rejects.toMatchObject({
        kind: 'unauthorized',
      });
      expect(onUnauthorized).toHaveBeenCalledTimes(1);
    });

    it('times out a Hub that stalls while sending the file', async () => {
      vi.useFakeTimers();
      const client = new HubHttpClient({
        timeoutMs: 50,
        fetch: async (_url, init) =>
          ({
            ok: true,
            status: 200,
            blob: () =>
              new Promise<Blob>((_resolve, reject) =>
                init.signal?.addEventListener('abort', () =>
                  reject(new DOMException('Aborted', 'AbortError')),
                ),
              ),
          }) as Response,
      });

      const assertion = expect(client.getBlob('/api/x')).rejects.toMatchObject({
        kind: 'timeout',
      });
      await vi.advanceTimersByTimeAsync(50);
      await assertion;
    });
  });
});
