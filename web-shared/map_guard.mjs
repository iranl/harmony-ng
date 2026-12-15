// One snapshot per editor and client, in memory only. No timers or control requests.
const sessions = new WeakMap();
const selected = new WeakMap();
const stale = 'Hub, access or settings changed. Reopen the editor before saving.';
const uncertain = 'Save unconfirmed. Reload the remote and check its assignments before trying again.';
const check = value => { if (!value) throw new Error(stale); };
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const key = slot => slot ? 'rf' : 'bt';
const route = slot => slot ? '/api/rf-mapping?slot=' + slot : '/api/remote-mapping';
const read = (client, path) => client.request('/api/' + path, { cache: 'no-store' });
const getMap = (client, slot) => client.request(route(slot), { cache: 'no-store' });

// JSON object order is insignificant. Array order and the types of values matter.
function canonical(value) {
  return JSON.stringify(value, (_, v) => object(v)
    ? Object.fromEntries(Object.keys(v).sort().map(k => [k, v[k]])) : v);
}

const validId = id => typeof id === 'string' && /^[!-~]+$/.test(id) && !/^unknown$/i.test(id);

// Keep the first Hub identity for this connection. A status refresh from a
// replacement Hub must never silently rebind an already open device editor.
export function observeStatus(client, status) {
  const pin = selected.get(client);
  if (validId(status?.hub_id) && (!pin || pin.url !== client.baseUrl || pin.session !== client.sessionVersion)) {
    selected.set(client, { id: status.hub_id, url: client.baseUrl, session: client.sessionVersion });
  }
}

export function editsConfiguration(path) {
  return /^(?:\/api\/(?:activity-save|activity-delete|device-save|device-delete|rf\/remote-config|ui-remote-layout)|\/ir\/(?:device|delete-device|new-device|device-power|device-mqtt))(?:\?|$)/.test(path);
}

export async function checkConfiguration(client) {
  const pin = selected.get(client);
  check(pin && pin.url === client.baseUrl && pin.session === client.sessionVersion);
  const status = await read(client, 'status');
  check(pin === selected.get(client) && pin.url === client.baseUrl && pin.session === client.sessionVersion
    && status.hub_id === pin.id && status.role === 'admin');
}

export function rfSlot(value) {
  const slot = Number(value);
  check(Number.isInteger(slot) && slot >= 1 && slot <= 6);
  return slot;
}

function current(client, entry) {
  return sessions.get(client)?.[key(entry.slot)] === entry
    && entry.url === client.baseUrl && entry.session === client.sessionVersion;
}

// Keep RF target selection tied to the exact inventory used to open the map.
// Mirror app/matter_targets.rs. A device name alone never identifies a bridge.
const bridge = 'harmony-matter';
export const isMatter = d => d?.plugin === bridge || (d?.plugin == null && d?.type === 'plugin:' + bridge);

function matterInventory(devices, plugins) {
  const providers = plugins.filter(p => p.id === bridge);
  const active = providers.length === 1 && providers[0].enabled === true
    && providers[0].running === true && providers[0].compatible !== false;
  const ids = devices.filter(isMatter).map(d => String(d.id));
  const valid = (s, limit) => typeof s === 'string' && s.trim() && !/[\x00-\x1f\x7f]/.test(s)
    && new TextEncoder().encode(s).length < limit;
  const buttons = [];
  for (const deviceId of ids) {
    const matches = devices.filter(d => String(d.id) === deviceId);
    if (!active || matches.length !== 1 || !valid(deviceId, 64)) continue;
    const d = matches[0];
    if (!(typeof d.id === 'string' || Number.isSafeInteger(d.id)) || !Array.isArray(d.commands)) continue;
    const commands = d.commands.map(c => typeof c === 'string' ? { name: c } : c);
    for (const c of commands) {
      if (typeof c?.name !== 'string' || !/^Button[1-7]$/.test(c.name)
          || (c.plugin && c.plugin !== bridge)
          || (c.keyCode && c.keyCode !== 'PLUGIN:' + bridge + ':' + c.name)
          || commands.filter(v => typeof v?.name === 'string' && v.name.toLowerCase() === c.name.toLowerCase()).length !== 1) continue;
      const action = { type: 'command', action: 'device_cmd', deviceId, command: c.name };
      if (c.id != null && c.id !== '') {
        if (!(typeof c.id === 'string' || Number.isSafeInteger(c.id)) || !valid(String(c.id), 32)) continue;
        action.commandId = String(c.id);
      }
      if (c.transport) action.transport = c.transport;
      if (c.plugin) action.plugin = bridge;
      if (c.transport && !valid(c.transport, 16)) continue;
      const label = valid(c.label, 65) ? c.label.trim() : '';
      buttons.push({ action, label, number: c.name.slice(-1), device: d.name !== 'Matter buttons' && valid(d.name, 129) ? d.name : '' });
    }
  }
  return { ids, buttons };
}

export function rfMatter(client, slot) {
  const entry = sessions.get(client)?.rf;
  return entry?.ready && entry.slot === Number(slot) && current(client, entry)
    ? entry.matter.buttons.map(b => ({ ...b, action: { ...b.action } })) : [];
}

function checkMatter(before, body) {
  const { ids, buttons } = before.matter;
  if (!ids.length) return;
  for (const [id, keys] of Object.entries(body.devices || {})) {
    if (ids.includes(id)) check(canonical(keys) === canonical(before.map.devices?.[id]));
  }
  for (const scope of ['activities', 'devices']) {
    for (const [id, keys] of Object.entries(body[scope] || {})) {
      for (const [key, binding] of Object.entries(keys || {})) {
        if (!object(binding) || !ids.includes(String(binding.deviceId))
            || canonical(binding) === canonical(before.map[scope]?.[id]?.[key])) continue;
        const { confirm, ...action } = binding;
        check(scope === 'activities' && (confirm === undefined || typeof confirm === 'boolean')
          && buttons.some(b => canonical(b.action) === canonical(action)));
      }
    }
  }
}

async function snapshot(client, slot) {
  const remote = await read(client, slot ? 'rf/status' : 'bt-status');
  check(remote && remote.running !== false);
  let handset;
  if (slot) {
    const slots = remote.slots?.filter(r => Number(r.slot) === slot);
    check(slots?.length === 1 && slots[0].active === true);
    const r = slots[0];
    const address = r.rf_address || r.address;
    check(r.remote_id || (/^[0-9a-f]{8}$/i.test(address) && address !== '00000000'));
    handset = remote.slots.map(s => [s.slot, s.active, s.remote_id, s.rf_address || s.address,
      s.model, s.equad_id, s.has_screen]);
  } else {
    const address = remote.remote?.addr || remote.target;
    check(address && address !== '00:00:00:00:00:00');
    handset = [address, remote.bd_remote?.addr, remote.bd_remote?.scoped_mapping];
  }
  let plugins;
  try {
    plugins = (await read(client, 'plugins')).plugins;
  } catch (err) {
    if (![404, 501].includes(err.status)) throw err;
    plugins = [];
  }
  const activities = (await read(client, 'activities')).activities;
  const devices = (await read(client, 'inventory')).devices;
  check([activities, devices, plugins].every(Array.isArray));
  const state = plugins.map(p => [p.id, p.version, p.enabled, p.running, p.compatible, p.manifest]);
  const map = await getMap(client, slot);
  check(object(map) && map.ok !== false);
  return { map, matter: slot ? matterInventory(devices, plugins) : null, context: canonical([handset, state, activities, devices]) };
}

export async function openMap(client, slot) {
  check(Number.isInteger(slot) && slot >= 0 && slot <= 6);
  if (!sessions.has(client)) sessions.set(client, {});
  const book = sessions.get(client);
  const entry = { slot, url: client.baseUrl, session: client.sessionVersion };
  book[key(slot)] = entry;
  const status = await read(client, 'status');
  const id = status.hub_id;
  check(validId(id) && (!selected.has(client) || selected.get(client).id === id));
  const { map, context, matter } = await snapshot(client, slot);
  const after = await read(client, 'status');
  check(current(client, entry) && after.hub_id === id);
  Object.assign(entry, { id, context, matter, original: canonical(map), ready: status.role === 'admin' && after.role === 'admin' });
  return map;
}

export function copyMap(client, from, to, options) {
  from = rfSlot(from);
  to = rfSlot(to);
  check(from !== to);
  return saveMap(client, to, { ...options, from, to }, true);
}

// Mirror the Hub's documented screenless copy transformation for verification.
// Settings-only copies must leave the entire destination key map intact.
function copiedMap(source, target, options, ack) {
  check(ack.from === options.from && ack.to === options.to);
  if (options.copyMappings === false) {
    check(ack.copiedSettings === true && ack.copiedMappings === false);
    return target;
  }
  check(ack.copiedMappings === true);
  const result = source.ok === true && source.mappings?.length === 0 && !source.activities
    ? { activities: {}, devices: {} } : source;
  if (ack.sanitizedForScreenless === true) {
    for (const activity of Object.values(result.activities || {})) {
      for (const name of ['screen_buttons', 'favorites', 'favoritesEnabled', 'favoritesIconOnly',
        'SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap', 'icon']) delete activity[name];
    }
    delete result.devices;
  }
  return result;
}

export async function saveMap(client, slot, data, copy = false) {
  const entry = sessions.get(client)?.[key(slot)];
  check(entry?.ready && entry.slot === slot && current(client, entry));
  entry.ready = false;
  let sent = false;
  try {
    const body = JSON.parse(JSON.stringify(data));
    check(object(body) && (!slot || body.slot === undefined || body.slot === slot));
    const before = await snapshot(client, slot);
    check(before.context === entry.context && canonical(before.map) === entry.original);
    if (slot && !copy) checkMatter(before, body);
    // The browser edits B25 keys only. A clear or preset must preserve scoped Sony bindings.
    if (!slot && !copy) {
      for (const [activity, keys] of Object.entries(before.map.activities || {})) {
        for (const [name, action] of Object.entries(keys)) {
          if (name.startsWith('ps3:')) {
            check(object(body.activities) && !['__proto__', 'constructor', 'prototype'].includes(activity));
            if (!Object.prototype.hasOwnProperty.call(body.activities, activity)) body.activities[activity] = {};
            check(object(body.activities[activity]));
            body.activities[activity][name] = action;
          }
        }
      }
    }
    const source = copy && body.copyMappings !== false ? await getMap(client, body.from) : null;
    if (copy && body.copyMappings !== false) check(object(source) && source.ok !== false);
    const expected = canonical(body);
    const status = await read(client, 'status');
    check(current(client, entry) && status.hub_id === entry.id && status.role === 'admin');
    sent = true;
    const ack = copy
      ? await client.postJson('/api/rf-mapping-copy?from=' + body.from + '&to=' + slot, body)
      : await client.postJson(slot ? '/api/rf-mapping-save?slot=' + slot : '/api/remote-mapping-save', body);
    check(ack?.ok === true);
    const saved = await getMap(client, slot);
    const result = copy ? canonical(copiedMap(source, before.map, body, ack)) : expected;
    check(object(saved) && canonical(saved) === result);
    const after = await read(client, 'status');
    check(current(client, entry) && after.hub_id === entry.id);
    if (!copy) Object.assign(entry, { original: expected, ready: true });
    return ack;
  } catch {
    throw new Error(sent ? uncertain : stale);
  }
}
