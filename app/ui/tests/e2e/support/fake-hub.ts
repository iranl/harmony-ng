import type { BrowserContext, Page, Route } from '@playwright/test';

type Role = 'admin' | 'user';

interface Account {
  password: string;
  role: Role;
}

interface Token {
  id: string;
  name: string;
  role: Role;
  owner: string;
  secret: string;
  created_at: number;
}

/** A token as the Hub lists it: never the token itself. */
const listed = ({ id, name, role, owner, created_at }: Token) => ({
  id,
  name,
  role,
  owner,
  created_at,
});

/** The routes a `user` may call (docs/API.md 11.5), for the admin/user matrix. */
const USER_ROUTES = new Set([
  'GET /api/status',
  'GET /api/auth/me',
  'GET /api/activities',
  'GET /api/inventory',
  'GET /api/auth/tokens',
  'POST /api/auth/tokens',
  'DELETE /api/auth/tokens',
  'POST /api/auth/logout',
]);

/**
 * A Hub's accounts, sessions and access tokens as docs/API.md 11 describes them, kept in memory
 * so that several browser contexts (an admin and a user) see the same Hub. `vite preview` has no
 * Hub: {@link install} answers its routes, on the page's origin or on another Hub's address.
 */
export class FakeHub {
  authEnabled: boolean;
  readonly accounts = new Map<string, Account>();
  readonly sessions = new Map<string, string>();
  readonly tokens = new Map<string, Token>();
  /** Every request, as `"<METHOD> <path>"`, for the tests to check what was asked. */
  readonly requests: string[] = [];
  readonly name: string;
  private next = 0;

  constructor(
    options: { authEnabled?: boolean; accounts?: Record<string, Account>; name?: string } = {},
  ) {
    this.name = options.name ?? 'Test Hub';
    this.authEnabled = options.authEnabled ?? true;
    for (const [username, account] of Object.entries(options.accounts ?? {})) {
      this.accounts.set(username, account);
    }
  }

  /** Answers the Hub routes for `target`; `origin` is another Hub's address (CORS like a Hub). */
  async install(target: Page | BrowserContext, origin?: string): Promise<void> {
    const prefix = origin ?? '**';
    const handler = (route: Route) => this.answer(route, origin !== undefined);
    for (const path of ['/health', '/api/**']) await target.route(`${prefix}${path}`, handler);
    // No event stream: the app reads what it needs over REST.
    await target.route(`${prefix}/ws**`, (route) => route.abort());
  }

  /** Makes a token as if made earlier, returning its secret. */
  addToken(owner: string, name: string, role: Role): Token {
    this.next += 1;
    const token = {
      id: `tok_${this.next}`,
      name,
      role,
      owner,
      secret: `pat_${this.next}`,
      created_at: 1_765_000_000,
    };
    this.tokens.set(token.id, token);
    return token;
  }

  /** A session that ran out on the Hub. */
  expireSessions(): void {
    this.sessions.clear();
  }

  private caller(authorization: string | undefined): { username: string; role: Role } | null {
    if (!this.authEnabled) return { username: 'admin', role: 'admin' };
    const secret = authorization?.replace(/^Bearer /, '') ?? '';
    const username =
      this.sessions.get(secret) ??
      [...this.tokens.values()].find((token) => token.secret === secret)?.owner;
    const account = username === undefined ? undefined : this.accounts.get(username);
    return account && username ? { username, role: account.role } : null;
  }

  private async answer(route: Route, crossOrigin: boolean): Promise<void> {
    const request = route.request();
    const cors: Record<string, string> = crossOrigin
      ? {
          'Access-Control-Allow-Origin': '*',
          'Access-Control-Allow-Headers': 'Authorization, Content-Type, Accept',
          'Access-Control-Allow-Methods': 'GET, POST, DELETE, OPTIONS',
        }
      : {};
    if (request.method() === 'OPTIONS') return route.fulfill({ status: 204, headers: cors });
    const url = new URL(request.url());
    const key = `${request.method()} ${url.pathname}`;
    this.requests.push(`${key}${url.search}`);
    const reply = (status: number, json: unknown) => route.fulfill({ status, json, headers: cors });
    const body = (): Record<string, unknown> =>
      (request.postDataJSON() as Record<string, unknown> | null) ?? {};

    if (key === 'GET /health')
      return reply(200, { status: 'ok', service: 'hub_daemon', version: '4.0.0' });
    if (key === 'POST /api/auth/token') {
      const { username, password } = body() as { username: string; password: string };
      const account = this.accounts.get(username);
      if (this.authEnabled && account?.password !== password) {
        return reply(401, { ok: false, error: 'Invalid username or password' });
      }
      const role = this.authEnabled ? account!.role : 'admin';
      this.next += 1;
      const token = `hht_${this.next}`;
      this.sessions.set(token, username);
      return reply(200, {
        ok: true,
        access_token: token,
        token_type: 'Bearer',
        expires_in: 86400,
        username,
        role,
      });
    }

    const authorization = request.headers()['authorization'];
    const caller = this.caller(authorization);
    if (key === 'POST /api/auth/logout') {
      this.sessions.delete(authorization?.replace(/^Bearer /, '') ?? '');
      return reply(200, { ok: true });
    }
    if (key === 'GET /api/auth/me') {
      if (!this.authEnabled)
        return reply(200, {
          ok: true,
          auth_enabled: false,
          authenticated: true,
          username: 'admin',
          role: 'admin',
        });
      return caller
        ? reply(200, { ok: true, auth_enabled: true, authenticated: true, ...caller })
        : reply(401, { ok: false, error: 'Unauthorized' });
    }
    if (!caller) return reply(401, { ok: false, error: 'Unauthorized' });
    if (caller.role === 'user' && !USER_ROUTES.has(key)) {
      return reply(403, { ok: false, error: 'Forbidden: Admin access required' });
    }
    return reply(200, this.route(key, url, body, caller));
  }

  private route(
    key: string,
    url: URL,
    body: () => Record<string, unknown>,
    caller: { username: string; role: Role },
  ): unknown {
    switch (key) {
      case 'GET /api/status':
        return { ok: true, hub_name: this.name };
      case 'GET /api/users':
        return {
          ok: true,
          auth_enabled: this.authEnabled,
          users: [...this.accounts].map(([username, { role }]) => ({ username, role })),
        };
      case 'POST /api/users': {
        const { username, password, role } = body() as {
          username: string;
          password?: string;
          role: Role;
        };
        const known = this.accounts.get(username);
        this.accounts.set(username, { password: password ?? known!.password, role });
        return { ok: true, message: 'User account saved' };
      }
      case 'DELETE /api/users': {
        const username = url.searchParams.get('username') ?? '';
        this.accounts.delete(username);
        for (const [id, token] of this.tokens) if (token.owner === username) this.tokens.delete(id);
        for (const [secret, owner] of this.sessions)
          if (owner === username) this.sessions.delete(secret);
        return { ok: true };
      }
      case 'POST /api/system-action': {
        const { authEnabled, authUsername, authPassword } = body() as {
          authEnabled?: boolean;
          authUsername?: string;
          authPassword?: string;
        };
        if (authUsername && authPassword)
          this.accounts.set(authUsername, { password: authPassword, role: 'admin' });
        const turnedOn = authEnabled === true && !this.authEnabled;
        if (authEnabled !== undefined) {
          this.authEnabled = authEnabled;
          this.sessions.clear();
        }
        const toCheck = turnedOn
          ? {
              users: [...this.accounts]
                .filter(([username]) => username !== authUsername)
                .map(([username, { role }]) => ({ username, role })),
              tokens: [...this.tokens.values()].map(listed),
            }
          : undefined;
        return { ok: true, auth_enabled: this.authEnabled, to_check: toCheck };
      }
      case 'GET /api/auth/tokens':
        return {
          ok: true,
          tokens: [...this.tokens.values()]
            .filter((token) => caller.role === 'admin' || token.owner === caller.username)
            .map(listed),
        };
      case 'POST /api/auth/tokens': {
        const { name, role } = body() as { name: string; role: Role };
        const token = this.addToken(caller.username, name, caller.role === 'admin' ? role : 'user');
        return { ok: true, id: token.id, name, role: token.role, token: token.secret };
      }
      case 'DELETE /api/auth/tokens':
        this.tokens.delete(url.searchParams.get('id') ?? '');
        return { ok: true };
      case 'GET /api/update-status':
        // Up to date and checked an hour ago, as a Hub that checks by itself: the app does not
        // ask it for a check when it opens.
        return {
          ok: true,
          current_version: '4.0.0',
          remote_version: 'v4.0.0',
          update_available: false,
          updating: false,
          update_state: 'idle',
          last_check: Math.floor(Date.now() / 1000) - 3600,
        };
      default:
        return { ok: true };
    }
  }
}
