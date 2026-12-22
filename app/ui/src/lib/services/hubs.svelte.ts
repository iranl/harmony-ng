/**
 * The Hubs this app knows and the one it talks to (docs/UI_DESIGN.md 7.6 Hubs and 7.7).
 *
 * No active Hub means the Hub that serves the page: the web app served by a Hub only ever talks to
 * that one, as the Hub refuses requests a browser sends from another site's page (docs/API.md,
 * "Requests from web pages"). Choosing another Hub is for the wrapped apps and for development on
 * `localhost`. This store keeps the list and the choice; `selectAppHub()` in `app-hub.ts` moves
 * the HTTP client, the session and the Hub store to the chosen Hub.
 */
import { isRecord } from '../util/guards';
import type { HubLogin } from './app-token';
import { normalizeHubUrl } from './hubUrl';
import { servedByHub } from './platform';
import { appTokenIdKey, sessionTokenKey } from './session.svelte';
import type { KeyValueStorage } from './storage';

/** Keys within the app storage prefix. */
export const SAVED_HUBS_KEY = 'hubs.saved';
export const ACTIVE_HUB_KEY = 'hubs.active';

export interface SavedHub {
  readonly id: string;
  readonly name: string;
  /** The Hub's origin, `http://192.168.1.20:8089`. */
  readonly url: string;
}

function readSavedHubs(storage: KeyValueStorage): SavedHub[] {
  let value: unknown;
  try {
    value = JSON.parse(storage.get(SAVED_HUBS_KEY) ?? '[]');
  } catch {
    return [];
  }
  if (!Array.isArray(value)) return [];
  return value.filter(
    (hub): hub is SavedHub =>
      isRecord(hub) &&
      typeof hub.id === 'string' &&
      hub.id !== '' &&
      typeof hub.name === 'string' &&
      typeof hub.url === 'string' &&
      normalizeHubUrl(hub.url) === hub.url,
  );
}

/**
 * Whether this app can talk to another Hub than the page's: a wrapped app, or a development
 * server on this computer. A Hub refuses requests a browser sends from another Hub's page.
 */
export function canChooseHub(location: Pick<Location, 'hostname'> = globalThis.location): boolean {
  return !servedByHub() || ['localhost', '127.0.0.1', '[::1]'].includes(location.hostname);
}

function newHubId(): string {
  return `hub-${Date.now().toString(36)}${Math.random().toString(36).slice(2, 6)}`;
}

export class HubsStore {
  hubs = $state<readonly SavedHub[]>([]);
  /** Null: the Hub that serves the page. */
  activeId = $state<string | null>(null);

  constructor(private readonly storage: KeyValueStorage) {
    this.hubs = readSavedHubs(storage);
    const active = storage.get(ACTIVE_HUB_KEY);
    this.activeId = this.hubs.some((hub) => hub.id === active) ? active : null;
  }

  get active(): SavedHub | null {
    return this.hubs.find((hub) => hub.id === this.activeId) ?? null;
  }

  /** The HTTP client's base URL: empty for the Hub that serves the page. */
  get baseUrl(): string {
    return this.active?.url ?? '';
  }

  /** Where the active Hub's session token is kept: one token per Hub. */
  get tokenKey(): string {
    return sessionTokenKey(this.activeId);
  }

  /** A saved Hub keeps an app token, whose id is kept here (session.svelte.ts `SessionHub`). */
  get tokenIdKey(): string | null {
    return this.activeId === null ? null : appTokenIdKey(this.activeId);
  }

  /** The token kept for a saved Hub, and its id when it is an app token. */
  login(id: string): Pick<HubLogin, 'token' | 'tokenId'> | null {
    const token = this.storage.get(sessionTokenKey(id));
    return token === null ? null : { token, tokenId: this.storage.get(appTokenIdKey(id)) };
  }

  /** Keeps the app token made for a saved Hub (app-token.ts), never a password. */
  saveLogin(id: string, login: Pick<HubLogin, 'token' | 'tokenId'>): void {
    this.storage.set(sessionTokenKey(id), login.token);
    if (login.tokenId === null) this.storage.remove(appTokenIdKey(id));
    else this.storage.set(appTokenIdKey(id), login.tokenId);
  }

  /** Forgets the token kept for a saved Hub. */
  forgetLogin(id: string): void {
    this.storage.remove(sessionTokenKey(id));
    this.storage.remove(appTokenIdKey(id));
  }

  /**
   * Saves a Hub; an address already saved keeps its entry and takes the new name. Throws on an
   * address {@link normalizeHubUrl} refuses.
   */
  add(name: string, address: string): SavedHub {
    const url = normalizeHubUrl(address);
    if (!url) throw new Error(`Not a Hub address: ${address}`);
    const known = this.hubs.find((hub) => hub.url === url);
    const hub: SavedHub = { id: known?.id ?? newHubId(), name: name.trim() || url, url };
    this.hubs = known
      ? this.hubs.map((saved) => (saved.id === hub.id ? hub : saved))
      : [...this.hubs, hub];
    this.save();
    return hub;
  }

  /**
   * Renames a saved Hub or gives it another address. Throws on an address {@link normalizeHubUrl}
   * refuses, or one another saved Hub has.
   */
  update(id: string, name: string, address: string): SavedHub {
    const url = normalizeHubUrl(address);
    if (!url) throw new Error(`Not a Hub address: ${address}`);
    if (this.hubs.some((hub) => hub.url === url && hub.id !== id)) {
      throw new Error(`Already saved: ${url}`);
    }
    const hub: SavedHub = { id, name: name.trim() || url, url };
    this.hubs = this.hubs.map((saved) => (saved.id === id ? hub : saved));
    this.save();
    return hub;
  }

  /** Forgets a Hub and its token; the active one gives way to the page's Hub. */
  remove(id: string): void {
    if (!this.hubs.some((hub) => hub.id === id)) return;
    this.hubs = this.hubs.filter((hub) => hub.id !== id);
    this.forgetLogin(id);
    if (this.activeId === id) this.select(null);
    this.save();
  }

  /** Makes a saved Hub, or the page's Hub (null), the active one. False for an unknown id. */
  select(id: string | null): boolean {
    if (id !== null && !this.hubs.some((hub) => hub.id === id)) return false;
    this.activeId = id;
    if (id === null) this.storage.remove(ACTIVE_HUB_KEY);
    else this.storage.set(ACTIVE_HUB_KEY, id);
    return true;
  }

  private save(): void {
    this.storage.set(SAVED_HUBS_KEY, JSON.stringify(this.hubs));
  }
}
