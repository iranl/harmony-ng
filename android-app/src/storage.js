import { parseHubAddress } from './hub_address.js';
import { Preferences } from '@capacitor/preferences';

const HUBS_KEY = 'harmony_saved_hubs';
const ACTIVE_HUB_KEY = 'harmony_active_hub_id';
const LAYOUT_PREFIX = 'harmony_layout_';

async function prefGet(key) {
  try {
    const { value } = await Preferences.get({ key });
    return value ? JSON.parse(value) : null;
  } catch {
    const raw = localStorage.getItem(key);
    return raw ? JSON.parse(raw) : null;
  }
}

async function prefSet(key, value) {
  const str = JSON.stringify(value);
  try {
    await Preferences.set({ key, value: str });
  } catch {
    localStorage.setItem(key, str);
  }
}

async function prefRemove(key) {
  try {
    await Preferences.remove({ key });
  } catch {
    localStorage.removeItem(key);
  }
}

// Older versions could save the entire HTTP URL in the host field. Reuse the
// editor's parser without rewriting storage or changing a bare IPv6 endpoint.
function normalizeSavedAddress(hub) {
  const host = hub?.host;
  if (typeof host !== 'string' || !/\/|:\d+$/.test(host)) return hub;
  // A pasted endpoint uses one port for HTTP and WebSocket, overriding a stale template wsPort.
  const address = parseHubAddress(host, hub.port);
  return address ? { ...hub, ...address, wsPort: address.port } : hub;
}

export async function getSavedHubs() {
  const hubs = await prefGet(HUBS_KEY);
  if (!Array.isArray(hubs)) return [];
  // Filter out any invalid, empty, or legacy localhost hubs
  return hubs.map(normalizeSavedAddress).filter(h => h && h.host && h.host !== 'localhost' && h.host !== '127.0.0.1');
}

// A Hub profile is stored without a password: the app keeps an access token instead
// (app_token.js). Older versions stored the password; it is dropped on the next save.
export async function saveHub(hub) {
  if (!hub || !hub.host || hub.host === 'localhost' || hub.host === '127.0.0.1') {
    return await getSavedHubs();
  }
  const hubs = await getSavedHubs();
  let index = hub.id ? hubs.findIndex(h => h.id === hub.id) : -1;
  if (index < 0) index = hubs.findIndex(h => h.host === hub.host);
  const merged = index >= 0 ? { ...hubs[index], ...hub } : { ...hub };
  delete merged.password;
  if (index >= 0) {
    hubs[index] = merged;
  } else {
    hubs.push(merged);
  }
  await prefSet(HUBS_KEY, hubs);
  return hubs;
}

// Remove every stored password, also from profiles the app no longer lists. Returns how many.
export async function forgetStoredPasswords() {
  const hubs = await prefGet(HUBS_KEY);
  if (!Array.isArray(hubs)) return 0;
  let n = 0;
  const clean = hubs.map(h => {
    if (h && typeof h === 'object' && 'password' in h) {
      n++;
      const { password, ...rest } = h;
      return rest;
    }
    return h;
  });
  if (n) await prefSet(HUBS_KEY, clean);
  return n;
}

export async function deleteHub(hubId) {
  let hubs = await getSavedHubs();
  hubs = hubs.filter(h => h.id !== hubId);
  await prefSet(HUBS_KEY, hubs);
  const activeId = await getActiveHubId();
  if (activeId === hubId) {
    const nextActive = hubs[0] ? hubs[0].id : null;
    await setActiveHubId(nextActive);
  }
  return hubs;
}

export async function getActiveHubId() {
  const id = await prefGet(ACTIVE_HUB_KEY);
  if (id) return id;
  const hubs = await getSavedHubs();
  return hubs[0] ? hubs[0].id : null;
}

export async function setActiveHubId(hubId) {
  await prefSet(ACTIVE_HUB_KEY, hubId);
}

export async function getActiveHub() {
  const id = await getActiveHubId();
  const hubs = await getSavedHubs();
  if (id) {
    const found = hubs.find(h => h.id === id);
    if (found && found.host && found.host !== 'localhost' && found.host !== '127.0.0.1') {
      return found;
    }
  }
  return (hubs[0] && hubs[0].host && hubs[0].host !== 'localhost' && hubs[0].host !== '127.0.0.1') ? hubs[0] : null;
}

export async function getRemoteLayout(scope, targetId) {
  const key = `${LAYOUT_PREFIX}${scope}_${targetId}`;
  return prefGet(key);
}

export async function saveRemoteLayout(scope, targetId, layout) {
  const key = `${LAYOUT_PREFIX}${scope}_${targetId}`;
  await prefSet(key, layout);
}

export async function resetRemoteLayout(scope, targetId) {
  const key = `${LAYOUT_PREFIX}${scope}_${targetId}`;
  await prefRemove(key);
}
