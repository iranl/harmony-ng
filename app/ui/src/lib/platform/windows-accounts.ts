// Native Windows credential selection. Only the short-lived IPC marker goes
// through the generic HTTP and WebSocket clients. No localStorage fallback.
import type { StoredLogin, CredentialStore } from '../services/auth';
import { LocalStorageStore } from '../services/storage';
import type { HubFetch } from '../services/http';

export type Profile = {
  id: string;
  name: string;
  address: string;
  username: string;
  label: string;
  role: string;
};
interface Selection {
  epoch: number;
  name: string;
  origin: string;
  warning: string;
  autoFill: string;
  /** Verified local identifier for explicit copy only. Never a request destination. */
  hubUri?: string | null;
  saved: Profile[];
  canRemember: boolean;
}
type Session = StoredLogin & { notice?: string | null; remembered: boolean };
type Invoke = <T>(command: string, args?: Record<string, unknown>) => Promise<T>;
export type AccountChoice = 'once' | 'remember' | Profile;
type WebSocketPlugin = typeof import('@tauri-apps/plugin-websocket').default;

export function retirePlaintextLogins(storage = new LocalStorageStore()): void {
  for (const key of storage.keys()) {
    // The old shell used harmony-ng.auth.<origin>. Never read or re-use one.
    if (/^auth\.https?:\/\//i.test(key)) storage.remove(key);
  }
}

export const noFallback: CredentialStore = {
  load: async () => null,
  save: async () => {
    throw new Error('Use the Windows account command.');
  },
  remove: async () => {},
};

export class WindowsAccounts {
  selected: Selection | null = null;
  notice: string | null = null;
  private generation = 0;
  constructor(private readonly invoke: Invoke) {}

  private async command<T>(action: Record<string, unknown>): Promise<T> {
    try {
      return await this.invoke<T>('windows_account', { action });
    } catch (reason) {
      // The Rust adapter converts all transport and firmware errors to fixed
      // prompts. Never stringify an IPC exception or a server response.
      const prompt =
        typeof reason === 'object' &&
        reason &&
        'prompt' in reason &&
        typeof reason.prompt === 'string'
          ? reason.prompt
          : 'Could not verify Hub access. Check your connection and try again.';
      // eslint-disable-next-line preserve-caught-error -- the original IPC error may contain private arguments.
      throw new Error(prompt);
    }
  }
  async select(origin: string, unit?: string): Promise<Selection> {
    const id = ++this.generation;
    this.selected = null;
    this.notice = null;
    const selected = await this.command<Selection>({ kind: 'select', origin, unit });
    if (id !== this.generation) throw new Error('Hub selection changed.');
    this.selected = selected;
    return selected;
  }
  async cancel(): Promise<void> {
    const epoch = this.selected?.epoch;
    this.generation++;
    this.selected = null;
    if (epoch !== undefined) await this.command({ kind: 'cancel', epoch }).catch(() => undefined);
  }
  profiles(): Promise<Profile[]> {
    return this.command({ kind: 'profiles' });
  }
  async forget(profile: Profile): Promise<void> {
    await this.command({ kind: 'forget', profile });
    if (this.selected)
      this.selected.saved = this.selected.saved.filter(
        (p) => p.address !== profile.address || p.id !== profile.id,
      );
  }
  private current(): Selection {
    if (!this.selected) throw new Error('Choose your Hub again.');
    return this.selected;
  }
  async restore(): Promise<Session | null> {
    const target = this.current();
    const { saved } = target;
    if (saved.length !== 1) return null;
    try {
      return await this.login('', '', saved[0]);
    } catch {
      if (target === this.selected) {
        target.saved = [];
        this.notice = 'Saved access could not be verified. Sign in again or check the Hub.';
      }
      return null;
    }
  }
  async login(username: string, password: string, choice: AccountChoice): Promise<Session> {
    const target = this.current();
    const id = ++this.generation;
    const epoch = target.epoch;
    if (choice === 'remember' && !target.canRemember) throw new Error('Try signing in once.');
    if (typeof choice !== 'string' && !target.saved.includes(choice))
      throw new Error('Choose the saved account again.');
    const login = await this.command<Session | null>(
      typeof choice === 'string'
        ? { kind: 'signIn', epoch, username, password, remember: choice === 'remember' }
        : { kind: 'restore', epoch, profile: choice },
    );
    if (!login || id !== this.generation || this.selected !== target)
      throw new Error('Select the Hub and sign in again.');
    this.notice = login.notice ?? null;
    return login;
  }
  async signOut(marker: string): Promise<void> {
    const target = this.current();
    this.generation++;
    this.notice = null;
    try {
      await this.command({ kind: 'signOut', epoch: target.epoch, marker });
    } catch (error) {
      this.notice = error instanceof Error ? error.message : 'Sign-out was not confirmed.';
    }
    target.saved = [];
  }
  private route(url: URL, marker?: string | null) {
    const { origin, epoch } = this.current();
    if (
      url.origin !== origin ||
      url.username ||
      url.password ||
      url.hash ||
      (marker && !/^native-\d+-\d+$/.test(marker))
    )
      throw new Error('Select your Hub again.');
    return { origin, epoch, marker: marker ?? null };
  }
  readonly fetch: HubFetch = async (input, init) => {
    const url = new URL(input);
    const marker = new Headers(init.headers).get('Authorization')?.replace(/^Bearer /i, '');
    const route = this.route(url, marker);
    const revision = this.generation;
    init.signal?.throwIfAborted();
    const reply = await this.command<{ status: number; body: string }>({
      kind: 'http',
      ...route,
      method: init.method ?? 'GET',
      path: url.pathname + url.search,
      body: init.body ?? null,
    });
    init.signal?.throwIfAborted();
    if (route.epoch !== this.current().epoch || revision !== this.generation)
      throw new Error('Hub selection changed.');
    if (reply.status === 401 && marker) {
      this.current().saved = [];
      this.notice = 'Access expired or was revoked. Sign in again.';
    }
    return new Response(reply.status === 204 ? null : reply.body, {
      status: reply.status,
      headers: { 'Content-Type': 'application/json' },
    });
  };
  async socket(input: string, plugin: WebSocketPlugin) {
    const url = new URL(input);
    if (url.protocol !== 'ws:' || url.pathname !== '/ws') throw new Error('Invalid Hub socket.');
    url.protocol = 'http:';
    const generation = this.generation;
    const route = this.route(url, url.searchParams.get('token'));
    const token = await this.command<string | null>({ kind: 'socket', ...route });
    if (generation !== this.generation || route.epoch !== this.current().epoch)
      throw new Error('Hub selection changed.');
    url.protocol = 'ws:';
    url.search = '';
    return plugin.connect(
      url.toString(),
      token ? { headers: { Authorization: 'Bearer ' + token } } : undefined,
    );
  }
}
