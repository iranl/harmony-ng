/**
 * The Hub form (docs/UI_INVENTORY.md 17.03, 17.04): name, address, and an optional user and
 * password used once to make this app's access token on the Hub. The password is never kept.
 */
import type { MessageKey } from '../../../lib/i18n/index.svelte';
import type { AccessHttp } from '../../../lib/services/access';
import { hubClient, reloadAppHub } from '../../../lib/services/app-hub';
import { checkLogin, createAppLogin, endLogin } from '../../../lib/services/app-token';
import type { HubsStore, SavedHub } from '../../../lib/services/hubs.svelte';
import { normalizeHubUrl } from '../../../lib/services/hubUrl';
import { probeHub } from '../../../lib/services/hub-scan.svelte';
import { nativeShell } from '../../../lib/services/platform';

export interface HubFormValues {
  name: string;
  address: string;
  username: string;
  password: string;
}

export type HubFormHubs = Pick<
  HubsStore,
  'hubs' | 'activeId' | 'add' | 'update' | 'login' | 'saveLogin' | 'forgetLogin'
>;

export interface HubFormDeps {
  hubs: HubFormHubs;
  clientFor?: (url: string) => AccessHttp;
  /** The active Hub's address or login changed: the app follows it. */
  reload?: () => Promise<void>;
}

/** Why the address cannot be saved: not a Hub address, or one already saved as another Hub. */
export function addressProblem(
  address: string,
  hubs: readonly SavedHub[],
  editing: SavedHub | null,
): MessageKey | null {
  const url = normalizeHubUrl(address);
  if (!url) return address.trim() ? 'hubs.address_invalid' : 'hubs.address_required';
  return hubs.some((hub) => hub.url === url && hub.id !== editing?.id)
    ? 'hubs.address_taken'
    : null;
}

export interface SavedHubResult {
  hub: SavedHub;
  /** A previous login of this app could not be deleted on the Hub: an admin can revoke it. */
  oldLoginKept: boolean;
}

/** The user name and password to sign in with; null unless the form has both. */
function credentials(values: HubFormValues): { username: string; password: string } | null {
  const username = values.username.trim();
  return username && values.password ? { username, password: values.password } : null;
}

/**
 * Saves the form. With a user name and password, the app token is made first: a refused login
 * saves nothing. A new login, or a new address, ends the login kept before.
 */
export async function saveHubForm(
  values: HubFormValues,
  editing: SavedHub | null,
  { hubs, clientFor = hubClient, reload = reloadAppHub }: HubFormDeps,
): Promise<SavedHubResult> {
  const url = normalizeHubUrl(values.address);
  if (!url) throw new Error(`Not a Hub address: ${values.address}`);
  await nativeShell()?.allowHub(url);
  const pair = credentials(values);
  const login = pair
    ? await createAppLogin(clientFor(url), pair.username, pair.password)
    : undefined;

  const hub = editing ? hubs.update(editing.id, values.name, url) : hubs.add(values.name, url);
  const old = editing ? hubs.login(editing.id) : null;
  let oldLoginKept = false;
  if (editing && old && (login !== undefined || editing.url !== hub.url)) {
    oldLoginKept = !(await endLogin(clientFor(editing.url), old));
    hubs.forgetLogin(hub.id);
  }
  if (login) hubs.saveLogin(hub.id, login);
  if (hub.id === hubs.activeId) await reload();
  return { hub, oldLoginKept };
}

export type HubTestResult =
  | { kind: 'found'; version?: string; login: 'accepted' | 'not-asked' }
  | { kind: 'no-hub' }
  /** The Hub refused the login; the error says why. */
  | { kind: 'refused'; error: unknown };

/** The form's Test: a Hub answers at the address, and takes the user name and password if given. */
export async function testHub(
  values: HubFormValues,
  clientFor: (url: string) => AccessHttp = hubClient,
): Promise<HubTestResult> {
  const url = normalizeHubUrl(values.address);
  if (url) await nativeShell()?.allowHub(url);
  const client = url ? clientFor(url) : null;
  const health = client ? await probeHub(client, { timeoutMs: 4000 }) : null;
  if (!client || !health) return { kind: 'no-hub' };
  const pair = credentials(values);
  if (!pair) return { kind: 'found', version: health.version, login: 'not-asked' };
  try {
    await checkLogin(client, pair.username, pair.password);
    return { kind: 'found', version: health.version, login: 'accepted' };
  } catch (error) {
    return { kind: 'refused', error };
  }
}
