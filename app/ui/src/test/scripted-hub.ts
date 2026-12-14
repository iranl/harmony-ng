import { vi } from 'vitest';
import { HubHttpClient } from '../lib/services/http';

/** One route's answer: a body (sent as JSON with 200), or a Response for anything else. */
export type ScriptedReply = unknown | ((init: RequestInit, url: URL) => Response | unknown);

/** A JSON answer with another status. */
export const reply = (status: number, body: unknown): Response => Response.json(body, { status });

/**
 * A real HubHttpClient on a fetch that answers `"<METHOD> <path>"` (the path without its query)
 * as the test says, and fails like an unreachable Hub for anything else. `fetch.mock.calls` holds
 * what was sent.
 */
export function scriptedHub(routes: Record<string, ScriptedReply>, baseUrl = 'http://hub.test') {
  const fetch = vi.fn(async (input: string, init: RequestInit) => {
    const url = new URL(input, baseUrl);
    const route = routes[`${init.method} ${url.pathname}`];
    if (route === undefined) throw new TypeError('Failed to fetch');
    const answer = typeof route === 'function' ? route(init, url) : route;
    return answer instanceof Response ? answer : Response.json(answer);
  });
  return { http: new HubHttpClient({ baseUrl, fetch }), fetch };
}

/** The requests sent, as `"<METHOD> <path+query>"`, with their Authorization and JSON body. */
export function sent(fetch: ReturnType<typeof scriptedHub>['fetch']) {
  return fetch.mock.calls.map(([input, init]) => {
    const url = new URL(input);
    return {
      request: `${init.method} ${url.pathname}${url.search}`,
      authorization: new Headers(init.headers).get('Authorization'),
      body: typeof init.body === 'string' ? (JSON.parse(init.body) as unknown) : undefined,
    };
  });
}
