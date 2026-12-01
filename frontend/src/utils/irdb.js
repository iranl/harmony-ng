/**
 * IR Database Search & Decoder Module
 * Comprehensive client-side index search, Pronto hex decoder, and
 * full official Logitech Harmony IR Archive integration (276,236 devices).
 */
import harmonyManufacturers from '../harmony_manufacturers.json';
import { t } from '../i18n/index.js';

export const HARMONY_ARCHIVE_CDN = 'https://cdn.jsdelivr.net/gh/pickysysadmin/logitech-harmony-ir-archive@main/';
export const HARMONY_ARCHIVE_RAW = 'https://raw.githubusercontent.com/pickysysadmin/logitech-harmony-ir-archive/main/';
export const HARMONY_ARCHIVE_FORK = 'https://raw.githubusercontent.com/iranl/logitech-harmony-ir-archive/main/';

export const IRDB_BASE = 'https://cdn.jsdelivr.net/gh/probonopd/irdb@master/codes/';
export const FLIPPER_BASE = 'https://cdn.jsdelivr.net/gh/Lucaslhm/Flipper-IRDB@main/';
export const FLIPPER_INDEX = 'https://api.github.com/repos/Lucaslhm/Flipper-IRDB/git/trees/main?recursive=1';
export const LIRC_BASE = 'https://raw.githubusercontent.com/probonopd/lirc-remotes/master/';
export const LIRC_INDEX = 'https://api.github.com/repos/probonopd/lirc-remotes/git/trees/master?recursive=1';
export const SMARTIR_BASE = 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/';
export const SMARTIR_INDEX = 'https://api.github.com/repos/smartHomeHub/SmartIR/git/trees/master?recursive=1';

export const irdbCache = { irdb: null, flipper: null, lirc: null, smartir: null, harmonyModels: {} };
export let irdbIndex = [];

export function getHarmonyManufacturers() {
  return harmonyManufacturers || [];
}

export function searchHarmonyManufacturers(q, limit = 50) {
  if (!q) return harmonyManufacturers.slice(0, limit);
  const clean = String(q).trim().toLowerCase();
  const startsWith = [];
  const contains = [];
  for (const m of harmonyManufacturers) {
    const low = m.toLowerCase();
    if (low.startsWith(clean)) startsWith.push(m);
    else if (low.includes(clean)) contains.push(m);
    if (startsWith.length >= limit) break;
  }
  return startsWith.concat(contains).slice(0, limit);
}

export async function fetchHarmonyModels(mfg) {
  if (!mfg) return [];
  if (irdbCache.harmonyModels[mfg]) return irdbCache.harmonyModels[mfg];
  const url = `${HARMONY_ARCHIVE_CDN}devices/${encodeURIComponent(mfg)}/index.json`;
  try {
    const r = await fetch(url);
    if (!r.ok) {
      const r2 = await fetch(`${HARMONY_ARCHIVE_RAW}devices/${encodeURIComponent(mfg)}/index.json`);
      if (!r2.ok) throw new Error(`HTTP ${r.status}`);
      const j2 = await r2.json();
      irdbCache.harmonyModels[mfg] = j2;
      return j2;
    }
    const j = await r.json();
    irdbCache.harmonyModels[mfg] = j;
    return j;
  } catch (err) {
    console.error(`Failed to fetch models for ${mfg}:`, err);
    throw err;
  }
}

export function searchHarmonyModels(models, q, limit = 50) {
  if (!models || !models.length) return [];
  if (!q) return models.filter(item => typeof item?.m === 'string' && item.m.trim()).slice(0, limit);
  const clean = String(q).trim().toLowerCase();
  const tokens = clean.split(/\s+/).filter(Boolean);
  return models.filter(item => {
    const m = (typeof item?.m === 'string' ? item.m : '').toLowerCase();
    return tokens.every(t => m.includes(t));
  }).slice(0, limit);
}

export async function fetchHarmonyDeviceDetail(mfg, filename) {
  const url = `${HARMONY_ARCHIVE_CDN}devices/${encodeURIComponent(mfg)}/${encodeURIComponent(filename)}`;
  let r = await fetch(url);
  if (!r.ok) {
    r = await fetch(`${HARMONY_ARCHIVE_RAW}devices/${encodeURIComponent(mfg)}/${encodeURIComponent(filename)}`);
  }
  if (!r.ok) throw new Error(t('harmony_detail_http_error', 'Failed to load device details: HTTP {status}', { status: r.status }));
  return r.json();
}

export async function fetchHarmonyCodeset(codesetPath) {
  if (!codesetPath) throw new Error(t('harmony_no_codeset', 'No codeset specified'));
  const cleanPath = codesetPath.replace(/^\//, '');
  const url = `${HARMONY_ARCHIVE_CDN}${cleanPath}`;
  let r = await fetch(url);
  if (!r.ok) {
    r = await fetch(`${HARMONY_ARCHIVE_RAW}${cleanPath}`);
  }
  if (!r.ok) throw new Error(t('harmony_codeset_http_error', 'Failed to load codeset: HTTP {status}', { status: r.status }));
  return r.json();
}

export function mapHarmonyDeviceType(typeId) {
  const map = {
    1: 'Television',
    2: 'VCR',
    3: 'CD Player',
    4: 'DVD Player',
    5: 'Laserdisc',
    6: 'Tape Deck',
    7: 'Tuner',
    8: 'MiniDisc',
    9: 'DAT',
    10: 'Satellite',
    11: 'Cable',
    12: 'PVR',
    13: 'Game Console',
    14: 'Media Player',
    15: 'Audio Receiver',
    16: 'Amplifier',
    17: 'Projector',
    18: 'Home Automation',
    19: 'Lighting',
    20: 'Climate',
    21: 'Audio Switcher',
    22: 'Video Switcher'
  };
  return map[typeId] || 'Generic';
}

export function buildDeviceFromHarmony(deviceDetail, codesetData, customName) {
  const mfg = deviceDetail.manufacturer || 'Generic';
  const model = deviceDetail.model || 'Device';
  const timing = deviceDetail.timing || {};
  const devId = 'd_' + (deviceDetail.globalDeviceId || Math.floor(Date.now() / 1000));

  const commands = (codesetData.commands || []).map((cmd, idx) => ({
    id: 'c_' + (idx + 1),
    name: safeImportName(cmd.name),
    raw: cmd.pronto || '',
    keycode: cmd.keycode || '',
    has_raw: cmd.pronto ? 1 : 0
  }));

  return {
    id: devId,
    name: customName || `${mfg} ${model}`,
    manufacturer: mfg,
    model: model,
    type: mapHarmonyDeviceType(deviceDetail.deviceType),
    controlPort: 7, // All IR ports
    power_on_delay: timing.powerOnDelay || 1500,
    inter_device_delay: timing.interDeviceDelay || 500,
    power: deviceDetail.power || null,
    inputs: deviceDetail.inputs || null,
    commands: commands
  };
}

export function sourceLabel(s) {
  return ({
    harmony: 'Logitech Harmony Official Archive (276k devices)',
    irdb: 'probonopd/irdb CSV',
    flipper: 'Flipper-IRDB',
    lirc: 'LIRC remotes',
    smartir: 'SmartIR JSON',
    remotecentral: 'RemoteCentral',
    custom: 'Pasted file or URL',
    stored: 'Saved device'
  }[s] || s || 'Unknown source');
}

export function safeImportName(s) {
  s = String(s || 'Command').replace(/[|"\\\r\n]/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 96);
  return s || 'Command';
}

export function decodeHtml(s) {
  const e = document.createElement('textarea');
  e.innerHTML = String(s || '');
  return e.value;
}

export function normText(s) {
  return String(s || '').toLowerCase().replace(/[^a-z0-9]+/g, ' ').trim();
}

export function queryTokens(s) {
  return normText(s).split(/\s+/).filter(Boolean);
}

export function rev8(v) {
  v = ((v & 240) >> 4) | ((v & 15) << 4);
  v = ((v & 204) >> 2) | ((v & 51) << 2);
  v = ((v & 170) >> 1) | ((v & 85) << 1);
  return v & 255;
}

export function keyFromParts(proto, d, s, f) {
  if (!/^(NEC|Samsung32|Pioneer)/i.test(proto)) return '';
  d = Number(d);
  const ss = String(s === undefined ? '' : s).trim();
  s = (ss === '' || ss === '-1') ? (d ^ 255) : Number(s);
  f = Number(f);
  if ([d, s, f].some(x => !Number.isFinite(x) || x < 0 || x > 255)) return '';
  if (/^Samsung32/i.test(proto)) s = d;
  const val = ((rev8(d) << 24) | (rev8(s) << 16) | (rev8(f) << 8) | rev8((~f) & 255)) >>> 0;
  return 'G:Toshiba 32 Bit:(0x' + val.toString(16).toUpperCase().padStart(8, '0') + ')(Repeat)():3';
}

export function harmonyRawFromTimings(freq, vals) {
  freq = Math.max(10000, Math.min(60000, Math.round(Number(freq) || 38000)));
  vals = (vals || []).map(v => Math.max(1, Math.min(0xfffff, Math.round(Math.abs(Number(v) || 0))))).filter(Boolean);
  if (vals.length === 3) vals.push(100000);
  if (vals.length < 4) return '';
  let raw = 'F' + freq.toString(16).toUpperCase();
  vals.forEach((v, i) => {
    raw += (i % 2 ? 'S' : 'P') + v.toString(16).toUpperCase();
  });
  return vals.length <= 2048 ? raw : ''; // IR_RAW_MAX_TIMINGS (payload/source/ir_encoder.h)
}

// Signed microseconds (+ mark, - space) as a Harmony raw code: neighbours with the same sign are one
// mark or one space, so marks and spaces stay in their places; a leading space is dropped. A list
// with no negative value is taken as marks and spaces by position.
export function rawFromSignedTimings(vals) {
  const n = [];
  const signed = (vals || []).some(v => Number(v) < 0);
  (vals || []).forEach(x => {
    const v = Number(x);
    if (!v || !Number.isFinite(v)) return;
    if (signed && n.length && (v > 0) === (n[n.length - 1] > 0)) n[n.length - 1] += v;
    else n.push(v);
  });
  while (n.length && n[0] < 0) n.shift();
  return harmonyRawFromTimings(38000, n);
}

// About the bytes one imported command adds to devices.json: the Hub stores the code twice
// (keyCode and raw), its name and about 100 bytes of fields and indentation
export function storedCommandBytes(name, code) {
  return 100 + String(name || '').length + 2 * String(code || '').length;
}

// Harmony raw codes sent one after the other as one code: a packet that ends with a mark gets a
// 100 ms gap; the carrier is the first one's
export function joinHarmonyRaw(raws) {
  const vals = [];
  raws.forEach(r => {
    const v = (String(r).match(/[PS][0-9A-Fa-f]+/g) || []).map(x => parseInt(x.slice(1), 16));
    if (v.length % 2) v.push(100000);
    vals.push(...v);
  });
  const freq = parseInt(String(raws[0] || '').slice(1).split(/[PS]/)[0], 16);
  return harmonyRawFromTimings(freq, vals);
}

export function prontoToHarmonyRaw(hex) {
  const words = String(hex || '').trim().split(/\s+/).filter(Boolean).map(x => parseInt(x, 16));
  if (words.length < 8 || words.some(x => !Number.isFinite(x))) return '';
  if (words[0] !== 0) return '';
  const unit = (words[1] || 1) * 0.241246;
  const freq = Math.round(1000000 / unit);
  const pairs = (words[2] || 0) + (words[3] || 0);
  const vals = words.slice(4, 4 + pairs * 2).map(w => Math.round(w * unit));
  return harmonyRawFromTimings(freq, vals);
}

// A Broadlink IR packet (SmartIR "Base64"): 0x26, repeat, little-endian length, then one byte
// per value or 0 and two bytes big-endian, in units of 8192/269 us; no carrier (38 kHz assumed)
export function broadlinkToHarmonyRaw(b64, defaultFreq = 38000) {
  try {
    let binary = '';
    // atob() refuses what Python's b64decode (Broadlink's tools) accepts: stray "=" or other
    // characters, a single leftover character
    let cleanB64 = String(b64 || '').replace(/[^A-Za-z0-9+/]/g, '');
    if (cleanB64.length % 4 === 1) cleanB64 = cleanB64.slice(0, -1);
    if (!cleanB64) return '';
    cleanB64 += '==='.slice((cleanB64.length + 3) % 4);
    if (typeof atob === 'function') {
      binary = atob(cleanB64);
    } else if (typeof Buffer !== 'undefined') {
      binary = Buffer.from(cleanB64, 'base64').toString('binary');
    } else {
      return '';
    }
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
    if (bytes.length < 4 || bytes[0] !== 0x26) return '';
    const length = bytes[2] | (bytes[3] << 8);
    if (length <= 0) return '';
    const end = Math.min(bytes.length, 4 + length);
    const vals = [];
    let i = 4;
    while (i < end) {
      let val = bytes[i++];
      if (val === 0) {
        if (i + 1 < end) {
          val = (bytes[i] << 8) | bytes[i + 1];
          i += 2;
        } else break;
      }
      if (val === 0) {
        // zero padding to the end is fine; a zero value inside would turn marks into spaces
        if (bytes.slice(i, end).every(b => b === 0)) break;
        return '';
      }
      vals.push(Math.round((val * 8192) / 269));
    }
    return harmonyRawFromTimings(defaultFreq, vals);
  } catch {
    return '';
  }
}

function hexBytes(v) {
  return String(v || '').trim().split(/\s+/).filter(Boolean).map(x => parseInt(x, 16) || 0);
}

function csvCells(line) {
  const out = [];
  let cur = '', q = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (ch === '"') {
      if (q && line[i + 1] === '"') {
        cur += '"';
        i++;
      } else q = !q;
    } else if (ch === ',' && !q) {
      out.push(cur);
      cur = '';
    } else cur += ch;
  }
  out.push(cur);
  return out.map(x => x.trim());
}

export function flipperEntries(t, path = '') {
  const out = [];
  let cur = {};
  function push() {
    if (!cur.name) { cur = {}; return; }
    let key = '', raw = '', meta = (cur.protocol || cur.type || 'raw');
    if (String(cur.type || '').toLowerCase() === 'parsed') {
      const a = hexBytes(cur.address), c = hexBytes(cur.command), p = cur.protocol || '';
      if (/^Samsung32/i.test(p)) key = keyFromParts(p, a[0], a[0], c[0]);
      else if (/^NEC/i.test(p)) key = keyFromParts(p, a[0], (a[0] ^ 255), c[0]);
      else if (/^Pioneer/i.test(p)) key = keyFromParts(p, a[0], (a[0] ^ 255), c[0]);
    } else if (String(cur.type || '').toLowerCase() === 'raw') {
      const vals = String(cur.data || '').trim().split(/\s+/).filter(Boolean).map(Number);
      raw = harmonyRawFromTimings(cur.frequency || 38000, vals);
      meta = 'raw timings ' + (cur.frequency || 38000) + ' Hz';
    }
    out.push({ name: cur.name, meta, keycode: key, raw });
    cur = {};
  }
  t.replace(/\r/g, '').split('\n').forEach(line => {
    line = line.trim();
    if (!line) return;
    if (line[0] === '#') { push(); return; }
    const i = line.indexOf(':');
    if (i < 0) return;
    const k = line.slice(0, i).trim().toLowerCase(), v = line.slice(i + 1).trim();
    if (k === 'name' && cur.name) push();
    cur[k] = cur[k] && k === 'data' ? cur[k] + ' ' + v : v;
  });
  push();
  return out;
}

export function lircEntries(t) {
  const out = [];
  const lines = t.replace(/\r/g, '').split('\n');
  let inCodes = false;
  for (let line of lines) {
    line = line.trim();
    if (/^begin\s+codes/i.test(line)) {
      inCodes = true;
      continue;
    }
    if (/^end\s+codes/i.test(line)) {
      inCodes = false;
      continue;
    }
    if (inCodes && line && !line.startsWith('#')) {
      const parts = line.split(/\s+/);
      if (parts.length >= 2) {
        const name = parts[0];
        const hex = parts[1];
        out.push({ name: safeImportName(name), meta: 'LIRC code', keycode: hex, raw: '' });
      }
    }
  }
  return out;
}

export function parseIrText(t, source, path) {
  t = String(t || '');
  let rows = [];
  const low = String(path || '').toLowerCase(), hint = String(source || '').toLowerCase();
  if (hint === 'flipper' || /\.ir$/.test(low) || /^Filetype:\s*IR/i.test(t)) {
    rows = rows.concat(flipperEntries(t, path));
  }
  if (hint === 'irdb' || /\.csv$/.test(low)) {
    rows = rows.concat(csvEntries(t));
  }
  if (hint === 'lirc' || /\.conf$/i.test(low) || /begin\s+remote/i.test(t)) {
    rows = rows.concat(lircEntries(t));
  }
  if (hint === 'smartir' || /\.json$/.test(low) || /^\s*[[{]/.test(t)) {
    try {
      const j = JSON.parse(t);
      const cmds = j.commands || j;
      // SmartIR: the controller the file is for; ESPHome/Xiaomi/LOOKin files hold other codes
      const enc = String(j.commandsEncoding || '').toLowerCase();
      const other = enc && !['base64', 'pronto', 'raw'].includes(enc) ? `${j.supportedController || ''} ${j.commandsEncoding}`.trim() : '';
      const META = new Set(['manufacturer', 'supportedModels', 'supportedController', 'commandsEncoding',
        'minTemperature', 'maxTemperature', 'precision', 'operationModes', 'fanModes', 'swingModes']);
      // a SmartIR state ("cool" > "auto" > "16") becomes "Cool Auto 16"; other files keep their keys
      const label = k => {
        if (!j.commands) return String(k);
        const s = String(k).replace(/_/g, ' ');
        return s.charAt(0).toUpperCase() + s.slice(1);
      };
      // the controller a code that cannot be sent is for, when it is not a Broadlink
      const ctrl = String(j.supportedController || '').trim();
      const why = other || (ctrl && !/broadlink/i.test(ctrl) ? ctrl : '');
      // a "Raw" code: signed microseconds (+ mark, - space), as a list or as text ("[-3478, 879,
      // ...]", "9040 -4410 ..."); a leading space is no part of the signal
      const rawTimings = vals => rawFromSignedTimings(vals);
      const decode = v => {
        if (Array.isArray(v)) return { raw: rawTimings(v), meta: 'Raw timing' };
        if (enc === 'raw') {
          const n = String(v).replace(/[[\]]/g, ' ').trim().split(/[\s,]+/).filter(Boolean).map(Number);
          if (n.length && n.every(Number.isFinite)) return { raw: rawTimings(n), meta: 'Raw timing' };
        }
        if (other) return { raw: '' };
        const pronto = prontoToHarmonyRaw(v);
        if (pronto) return { raw: pronto, meta: 'Pronto timing' };
        return { raw: broadlinkToHarmonyRaw(v), meta: 'Broadlink timing (38 kHz)' };
      };
      if (typeof cmds === 'object' && cmds !== null) {
        const flatten = (obj, prefix = '', keys = []) => {
          Object.entries(obj).forEach(([k, v]) => {
            if (!prefix && !j.commands && META.has(k)) return;
            if (/^[_$]/.test(k)) return; // "_comment", "$comment"
            const name = prefix ? `${prefix} ${label(k)}` : label(k);
            const path = [...keys, k];
            const numbers = Array.isArray(v) && v.length && v.every(Number.isFinite);
            const texts = Array.isArray(v) && v.length && v.every(x => typeof x === 'string');
            if (typeof v === 'string' || numbers || texts) {
              let raw = '', meta = '';
              if (texts) {
                // a list of codes sent one after the other: one code, each packet with its gap
                const parts = v.map(decode);
                raw = parts.every(p => p.raw) ? joinHarmonyRaw(parts.map(p => p.raw)) : '';
                meta = raw ? `${parts[0].meta}, ${v.length} codes` : '';
              } else {
                ({ raw, meta } = decode(v));
                if (!raw) meta = '';
              }
              // a Harmony keycode, plugin command or raw code as text is kept; anything else cannot be sent
              const code = !raw && typeof v === 'string' && /^(G:|HID:|PLUGIN:|F[0-9A-Fa-f]+[PS])/i.test(v.trim()) ? v.trim() : '';
              const row = {
                name: safeImportName(name),
                meta: meta || (code ? 'Code' : `Not supported${why ? ` (${why})` : ''}`),
                keycode: code,
                raw: raw || ''
              };
              // the air conditioner picker: SmartIR climate files (they all have operationModes)
              if (j.commands && j.operationModes && path.length > 1) row.climate = climateState(path);
              rows.push(row);
            } else if (typeof v === 'object' && v !== null && !Array.isArray(v)) {
              flatten(v, name, path);
            }
          });
        };
        flatten(cmds);
      }
    } catch { }
  }
  if (!rows.length) {
    const pronto = /((?:0000|0100|5000|6000|7000)(?:\s+[0-9a-fA-F]{4}){6,})/g;
    t.replace(/\r/g, '').split('\n').forEach((line, i) => {
      let m;
      while ((m = pronto.exec(line))) {
        const hex = m[1].replace(/\s+/g, ' ').trim();
        const raw = prontoToHarmonyRaw(hex);
        rows.push({ name: safeImportName(line.slice(0, m.index).trim() || `Command ${i + 1}`), meta: 'Pronto converted', raw });
      }
    });
  }
  return dedupeCommandRows(rows);
}

function csvEntries(t) {
  return t.replace(/\r/g, '').split('\n').map(x => x.trim()).filter(Boolean).map(line => {
    const p = csvCells(line), proto = p[1] || '', key = p[0] === 'functionname' ? '' : keyFromParts(proto, p[2] || '', p[3] || '', p[4] || '');
    return { name: p[0] || '', meta: proto, keycode: key, raw: '' };
  }).filter(r => r.name && r.name !== 'functionname');
}

// SmartIR climate files: a state "cool" > "auto" [> swing] > "16" as { mode, fan, swing, temp }
// (temp null when the last key is no number, as for fan_only)
function climateState(path) {
  const last = path[path.length - 1];
  const temp = /^\d+(\.\d+)?$/.test(String(last)) ? Number(last) : null;
  const mid = path.slice(1, temp === null ? undefined : -1);
  return { mode: String(path[0]), fan: mid[0] !== undefined ? String(mid[0]) : '', swing: mid[1] !== undefined ? String(mid[1]) : '', temp };
}

// The states a row stands for: its own and those of the rows with the same code that
// dedupeCommandRows dropped
const climatesOf = r => (r && (r.climates || (r.climate ? [r.climate] : []))) || [];

// What the climate rows offer, for the import picker; null for a file without them
export function climateOptions(rows) {
  const modes = [], fans = [], swings = [];
  let min = Infinity, max = -Infinity;
  const add = (list, v) => { if (v && !list.includes(v)) list.push(v); };
  (rows || []).forEach(r => {
    climatesOf(r).forEach(c => {
      add(modes, c.mode); add(fans, c.fan); add(swings, c.swing);
      if (c.temp !== null) { min = Math.min(min, c.temp); max = Math.max(max, c.temp); }
    });
  });
  if (!modes.length) return null;
  return { modes, fans, swings, min: min === Infinity ? null : min, max: max === -Infinity ? null : max };
}

// A row is in the choice { modes, fans, swings, min, max } when one of its states is; rows that
// are no state (Off) always are
export function climateMatch(row, sel) {
  const list = climatesOf(row);
  if (!list.length) return true;
  return list.some(c => sel.modes.includes(c.mode)
    && (!c.fan || sel.fans.includes(c.fan))
    && (!c.swing || sel.swings.includes(c.swing))
    && (c.temp === null || sel.min === null || sel.max === null || (c.temp >= sel.min && c.temp <= sel.max)));
}

// One row per code (a row without a code: per name). A dropped climate state joins the states of
// the row that keeps its code, so the picker still finds it.
function dedupeCommandRows(rows) {
  const seen = new Map(), names = new Set(), out = [];
  (rows || []).forEach(r => {
    if (!r || !r.name) return;
    const fp = (r.raw ? 'raw:' + r.raw : r.keycode ? 'key:' + r.keycode : 'name:' + r.name).toLowerCase();
    if (seen.has(fp)) {
      const kept = seen.get(fp);
      if (r.climate && kept.climate) kept.climates.push(r.climate);
      return;
    }
    let base = safeImportName(r.name), name = base, n = 2;
    while (names.has(name.toLowerCase())) name = `${base} ${n++}`;
    names.add(name.toLowerCase());
    const row = { ...r, name };
    if (row.climate) row.climates = [row.climate];
    seen.set(fp, row);
    out.push(row);
  });
  return out;
}

export async function loadIrdSource(src) {
  if (irdbCache[src]) return irdbCache[src];
  if (src === 'flipper') {
    const r = await fetch(FLIPPER_INDEX);
    const j = await r.json();
    const files = j.tree || j.files || [];
    irdbCache[src] = files.filter(x => !x.type || x.type === 'blob').map(x => (x.path || x.name || x).replace(/^\//, '')).filter(x => x.endsWith('.ir')).map(p => ({ source: src, path: p }));
  } else if (src === 'irdb') {
    const r = await fetch(IRDB_BASE + 'index');
    const t = await r.text();
    irdbCache[src] = t.replace(/\r/g, '').split('\n').map(x => x.trim()).filter(x => x.endsWith('.csv')).map(p => ({ source: src, path: p }));
  } else if (src === 'lirc') {
    try {
      const r = await fetch(LIRC_INDEX);
      const j = await r.json();
      const files = j.tree || j.files || [];
      irdbCache[src] = files.filter(x => !x.type || x.type === 'blob').map(x => (x.path || x.name || x).replace(/^\//, '')).filter(x => x.endsWith('.conf') || x.endsWith('.lircd.conf')).map(p => ({ source: src, path: p }));
    } catch {
      irdbCache[src] = [];
    }
  } else if (src === 'smartir') {
    try {
      const parseDocs = async (doc, category) => {
        const r = await fetch(SMARTIR_BASE + 'docs/' + doc);
        if (!r.ok) return [];
        const text = await r.text();
        const items = [];
        let currentBrand = '';
        for (const line of text.split('\n')) {
          const brandMatch = line.match(/^#{2,4}\s+(.+)/);
          if (brandMatch) {
            currentBrand = brandMatch[1].trim();
            continue;
          }
          const rowMatch = line.match(/\|?\s*\[?(\d{4})\]?(?:\([^)]+\))?\s*\|\s*([^|]+?)\s*\|/);
          if (rowMatch && currentBrand) {
            const code = rowMatch[1];
            const models = rowMatch[2].replace(/<br>/gi, ' ').trim();
            if (code !== 'Code') {
              items.push({
                source: 'smartir',
                path: `codes/${category}/${code}.json`,
                label: `${currentBrand} - ${models} (${code})`
              });
            }
          }
        }
        return items;
      };
      const lists = await Promise.all([
        parseDocs('CLIMATE.md', 'climate').catch(() => []),
        parseDocs('MEDIA_PLAYER.md', 'media_player').catch(() => []),
        parseDocs('FAN.md', 'fan').catch(() => []),
        parseDocs('LIGHT.md', 'light').catch(() => [])
      ]);
      const combined = [].concat(...lists);
      if (combined.length) {
        irdbCache[src] = combined;
      } else {
        const r = await fetch(SMARTIR_INDEX);
        const j = await r.json();
        const files = j.tree || j.files || [];
        irdbCache[src] = files.filter(x => !x.type || x.type === 'blob').map(x => (x.path || x.name || x).replace(/^\//, '')).filter(x => x.endsWith('.json') && x.includes('codes/')).map(p => ({ source: src, path: p }));
      }
    } catch {
      irdbCache[src] = [];
    }
  } else {
    irdbCache[src] = [];
  }
  return irdbCache[src];
}

export function rankIrdEntries(entries, q) {
  if (!q) return entries.slice(0, 100);
  const toks = queryTokens(q);
  return entries.filter(e => {
    const p = normText((e.label ? e.label + ' ' : '') + (e.path || ''));
    return toks.every(t => p.includes(t));
  }).slice(0, 100);
}

export async function fetchIrdFile(path, source) {
  let url = String(path || '').trim();
  if (/^https?:\/\//i.test(url)) {
    url = url.replace(/^https?:\/\/github\.com\/([^/]+)\/([^/]+)\/blob\//i, 'https://raw.githubusercontent.com/$1/$2/');
    url = url.replace(/^https?:\/\/github\.com\/([^/]+)\/([^/]+)\/raw\/refs\/heads\//i, 'https://raw.githubusercontent.com/$1/$2/');
    url = url.replace(/^https?:\/\/github\.com\/([^/]+)\/([^/]+)\/raw\//i, 'https://raw.githubusercontent.com/$1/$2/');
  } else if (source === 'flipper') {
    url = FLIPPER_BASE + url;
  } else if (source === 'irdb') {
    url = IRDB_BASE + url;
  } else if (source === 'lirc') {
    url = LIRC_BASE + url;
  } else if (source === 'smartir') {
    let sub = url.replace(/^\/+/, '');
    if (!sub.startsWith('codes/')) {
      if (/^(climate|media_player|fan|light)\//i.test(sub)) {
        sub = 'codes/' + sub;
      } else {
        const num = sub.replace(/\.json$/i, '');
        sub = `codes/climate/${num}.json`;
      }
    }
    if (!sub.endsWith('.json')) sub += '.json';
    url = SMARTIR_BASE + sub;
  }
  let res = await fetch(url);
  if (!res.ok && source === 'smartir' && url.includes('codes/climate/')) {
    const altUrl = url.replace('codes/climate/', 'codes/media_player/');
    try {
      const r2 = await fetch(altUrl);
      if (r2.ok) res = r2;
    } catch { }
  }
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  return res.text();
}
