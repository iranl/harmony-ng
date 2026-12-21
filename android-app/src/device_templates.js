/**
 * Curated device templates (harmony-ng-plugins/devices, format in its README.md): the index and
 * the templates come from GitHub through jsDelivr, else raw.githubusercontent. Template text is
 * untrusted: callers show it escaped, and the Hub checks the device it becomes.
 */
export const TEMPLATES_CDN = 'https://cdn.jsdelivr.net/gh/Harmony-NG/harmony-ng-plugins@main/';
export const TEMPLATES_RAW = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng-plugins/main/';
export const TEMPLATE_TRANSPORTS = ['ir', 'bt', 'http', 'tcp', 'mqtt', 'plugin'];

const cache = {};
const FETCH_TIMEOUT_MS = 10000;

async function fetchJson(rel) {
  if (cache[rel]) return cache[rel];
  let lastErr = null;
  for (const base of [TEMPLATES_CDN, TEMPLATES_RAW]) {
    try {
      // no-cache: the browser asks the CDN whether its copy changed (jsDelivr tells it to keep
      // the file 7 days), so a template merged since shows up at once; unchanged = a 304, no body
      const opts = { cache: 'no-cache' };
      if (typeof AbortSignal?.timeout === 'function') opts.signal = AbortSignal.timeout(FETCH_TIMEOUT_MS);
      const r = await fetch(base + rel, opts);
      if (!r.ok) throw new Error(`HTTP ${r.status}`);
      cache[rel] = await r.json();
      return cache[rel];
    } catch (err) {
      lastErr = err;
    }
  }
  throw lastErr || new Error('fetch failed');
}

export async function fetchTemplateIndex() {
  const j = await fetchJson('devices/index.json');
  const list = Array.isArray(j?.templates) ? j.templates : [];
  return list.filter(e => e && typeof e.id === 'string' && typeof e.name === 'string' &&
    typeof e.file === 'string' && /^devices\/[a-z0-9-]+\.json$/.test(e.file));
}

/* The {{key}} placeholders of the template's transports and commands */
export function templatePlaceholders(t) {
  const keys = new Set();
  const walk = v => {
    if (typeof v === 'string') for (const m of v.matchAll(/\{\{([a-zA-Z0-9_]+)\}\}/g)) keys.add(m[1]);
    else if (Array.isArray(v)) v.forEach(walk);
    else if (v && typeof v === 'object') Object.values(v).forEach(walk);
  };
  walk(t.transports);
  walk(t.commands);
  return [...keys];
}

export async function fetchTemplate(entry) {
  const t = await fetchJson(entry.file);
  if (!t || t.schema !== 1 || !t.transports || typeof t.transports !== 'object' || !Array.isArray(t.commands)) {
    throw new Error('not a device template (schema 1)');
  }
  /* a placeholder without a field would be posted empty (an empty host the Hub saves) */
  const fields = new Set(setupFields(t).map(f => f.key));
  const loose = templatePlaceholders(t).filter(k => !fields.has(k));
  if (loose.length) throw new Error(`not a device template: {{${loose[0]}}} has no setup field`);
  return t;
}

/* The template's transports in its order (the priority), each {key, label, default, plugin} */
export function templateTransports(t) {
  return Object.keys(t.transports || {}).filter(k => TEMPLATE_TRANSPORTS.includes(k)).map(k => {
    const v = t.transports[k] || {};
    return { key: k, label: typeof v.label === 'string' ? v.label : '', default: !!v.default,
      plugin: k === 'plugin' && typeof v.id === 'string' ? v.id : '' };
  });
}

/* {{key}} replaced with the setup value; a string that is only {{key}} takes the value as is
   (a number stays a number). Only the values' own keys: {{constructor}} is no value. */
export function fillPlaceholders(value, values) {
  const get = k => (Object.prototype.hasOwnProperty.call(values, k) ? values[k] ?? '' : '');
  if (typeof value === 'string') {
    const whole = value.match(/^\{\{([a-zA-Z0-9_]+)\}\}$/);
    if (whole) return get(whole[1]);
    return value.replace(/\{\{([a-zA-Z0-9_]+)\}\}/g, (_, k) => String(get(k)));
  }
  if (Array.isArray(value)) return value.map(v => fillPlaceholders(v, values));
  if (value && typeof value === 'object') {
    return Object.fromEntries(Object.entries(value).map(([k, v]) => [k, fillPlaceholders(v, values)]));
  }
  return value;
}

/* The template's setup fields: objects with a key, each key once (a template is untrusted) */
export function setupFields(t) {
  const seen = new Set();
  return (Array.isArray(t?.setup?.fields) ? t.setup.fields : []).filter(f => {
    if (!f || typeof f !== 'object' || typeof f.key !== 'string' || !/^[a-zA-Z0-9_]+$/.test(f.key) || seen.has(f.key)) return false;
    seen.add(f.key);
    return true;
  });
}

/* The host of an address as typed: a URL gives its host name ("http://user:pw@10.0.0.5:8080/x"
   is 10.0.0.5, "http://[fe80::1]/" is fe80::1); without a scheme a path, "user@" and a ":port"
   are dropped, "[fe80::1]:8080" is fe80::1, and a bare IPv6 address (two colons or more) stays. */
export function hostFromTyped(v) {
  let s = String(v);
  const scheme = /^[a-z][a-z0-9+.-]*:\/\//i;
  if (scheme.test(s)) {
    try {
      s = new URL(s).hostname;
    } catch (_) {
      s = s.replace(scheme, '');
    }
  }
  s = s.replace(/[/?#].*$/, '');
  s = s.slice(s.lastIndexOf('@') + 1);
  const br = s.match(/^\[([^\]]*)\](?::\d*)?$/);
  if (br) return br[1];
  if ((s.match(/:/g) || []).length === 1) s = s.replace(/:\d*$/, '');
  return s;
}

/* A number field's range: min / max of the template, else 1..65535 for the key "port" */
function numberRange(f) {
  const port = f.key.toLowerCase() === 'port';
  return {
    min: typeof f.min === 'number' ? f.min : (port ? 1 : -Infinity),
    max: typeof f.max === 'number' ? f.max : (port ? 65535 : Infinity)
  };
}

/* The setup values typed in, by field type, trimmed except a password (empty: the default). A
   number field takes only a whole number (else NaN, reported by badSetupFields); a host field
   keeps only the host (hostFromTyped). */
export function setupValues(t, typed) {
  const out = {};
  for (const f of setupFields(t)) {
    /* a password is taken as typed: spaces may be part of it */
    const trim = x => (f.type === 'password' ? x : x.trim());
    let v = typed[f.key];
    v = v === undefined || v === null ? '' : trim(String(v));
    if (v === '') v = f.default !== undefined ? trim(String(f.default)) : '';
    if (f.type === 'number') {
      out[f.key] = v === '' ? '' : (/^-?\d+$/.test(v) ? Number(v) : NaN);
    } else {
      if ((f.type === 'host' || f.key === 'host') && v) v = hostFromTyped(v);
      out[f.key] = v;
    }
  }
  return out;
}

/* The setup fields that are required and empty */
export function missingSetupFields(t, values) {
  return setupFields(t).filter(f => f.required && (values[f.key] === '' || values[f.key] === undefined));
}

/* The number fields with a value that is not a whole number in the field's range (numberRange) */
export function badSetupFields(t, values) {
  return setupFields(t).filter(f => {
    const v = values[f.key];
    if (f.type !== 'number' || v === '' || v === undefined) return false;
    const { min, max } = numberRange(f);
    return !Number.isInteger(v) || v < min || v > max;
  });
}

/* name, or "name 2", "name 3", ... when a device has it already (case ignored) */
export function uniqueDeviceName(name, taken) {
  const used = new Set((taken || []).map(n => String(n).toLowerCase()));
  if (!used.has(name.toLowerCase())) return name;
  for (let i = 2; ; i++) {
    if (!used.has(`${name} ${i}`.toLowerCase())) return `${name} ${i}`;
  }
}

/* A template's Bluetooth vendor or product id as the Hub stores it (0 to 0xFFFF): a number, a
   "0x000D" hex string or decimal digits. Undefined when the template's value cannot be used. */
function btSettingId(value) {
  if (typeof value === 'number') {
    return Number.isInteger(value) && value >= 0 && value <= 0xffff ? value : undefined;
  }
  if (typeof value !== 'string') return undefined;
  const trimmed = value.trim();
  const hex = /^0x([0-9a-f]{1,4})$/i.exec(trimmed);
  if (hex) return parseInt(hex[1], 16);
  if (!/^[0-9]{1,5}$/.test(trimmed)) return undefined;
  const decimal = parseInt(trimmed, 10);
  return decimal <= 0xffff ? decimal : undefined;
}

/* The combined device for the ticked transports (picked), in the template's order. Commands
   are taken transport by transport in that order, and of two with one name (case ignored: the
   Hub keeps one command per name) the earlier transport's is kept (harmony-ng-plugins
   devices/README.md). The plugin's default commands ("default_commands": true, pluginDef: the
   installed plugin) stand at the plugin's place, after the template's own plugin commands.
   name: the device's name (default the template's). */
export function buildDeviceFromTemplate(t, picked, values, pluginDef = null, name = '') {
  const order = templateTransports(t).map(x => x.key).filter(k => picked.includes(k));
  const str = v => (typeof v === 'string' ? v : '');
  const dev = {
    name: str(name).trim() || str(t.name) || 'Device', manufacturer: str(t.manufacturer) || 'Generic', model: str(t.model) || 'Generic',
    icon: str(t.icon) || 'generic', type: 'Combined', transports: order
  };
  for (const k of ['http', 'tcp']) {
    if (order.includes(k)) dev[k] = fillPlaceholders(t.transports[k]?.connection || {}, values);
  }
  const plug = t.transports.plugin || {};
  if (order.includes('plugin')) {
    dev.plugin = plug.id;
    dev.config = fillPlaceholders(plug.config || {}, values);
  }
  if (order.includes('mqtt')) {
    /* one topic level: letters and digits of any script, "_" for the rest ("Den / AVR" is den_avr,
       "テレビ" stays), "device" when nothing is left */
    const slug = dev.name.toLowerCase().replace(/[^\p{L}\p{N}_-]+/gu, '_').replace(/^_+|_+$/g, '') || 'device';
    dev.mqttTopic = `{base_topic}/button/${slug}/{command}`;
    dev.mqttPulseMs = 1000;
  }
  if (order.includes('bt')) {
    const settings = t.transports.bt?.settings;
    if (settings && typeof settings === 'object' && !Array.isArray(settings)) {
      const filled = fillPlaceholders(settings, values);
      const vendorId = btSettingId(filled.vendor_id);
      if (vendorId !== undefined) dev.btVendorId = vendorId;
      const productId = btSettingId(filled.product_id);
      if (productId !== undefined) dev.btProductId = productId;
      const name = typeof filled.name === 'string' ? filled.name.trim() : '';
      if (name) dev.btName = name;
    }
  }
  const names = new Set();
  const commands = [];
  const add = (c, k) => {
    const key = c.name.toLowerCase();
    if (names.has(key)) return;
    names.add(key);
    const cmd = fillPlaceholders({ ...c, transport: k }, values);
    if (cmd.keyCode && !cmd.raw) cmd.raw = cmd.keyCode;
    commands.push(cmd);
  };
  for (const k of order) {
    for (const c of t.commands) {
      if (c && c.transport === k && typeof c.name === 'string' && c.name) add(c, k);
    }
    if (k === 'plugin' && plug.default_commands && pluginDef) {
      for (const c of pluginDef.device_definition?.default_commands || []) {
        if (!c || typeof c.name !== 'string' || !c.name) continue;
        if (c.transport === 'macro') {
          add({
            name: c.name,
            ...(typeof c.commandClass === 'string' && c.commandClass ? { commandClass: c.commandClass } : {}),
            ...(Array.isArray(c.macroSteps) ? { macroSteps: c.macroSteps } : {}),
          }, 'macro');
        } else {
          add({ name: c.name, keyCode: c.keyCode || `PLUGIN:${plug.id}:${c.name}`,
            ...(typeof c.commandClass === 'string' && c.commandClass ? { commandClass: c.commandClass } : {}),
            ...(Array.isArray(c.range) ? { range: c.range } : {}) }, 'plugin');
        }
      }
    }
  }
  dev.commands = commands;
  return dev;
}
