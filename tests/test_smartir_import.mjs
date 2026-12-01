// SmartIR import of both web UIs' irdb.js (offline: fetch is stubbed, the docs come from here):
// - Broadlink packets decode to exact timings (NEC frame: 9014, 4507, 548, ..., 101502 us), also
//   with the padding atob() refuses; a zero value inside a packet refuses it, zero padding not
// - rows that cannot be sent (RF packets, codes for other controllers) have no code and are not
//   ticked; "Raw" lists (signed microseconds) decode
// - names: a SmartIR state becomes "Cool Auto 18"; other JSON keeps its keys
// - the catalog reads CLIMATE, MEDIA_PLAYER, FAN and LIGHT; paths resolve to their folder
// - the batch save goes in pieces under the Hub's 64 KB body limit
// - the air conditioner picker: each state row knows its mode, fan, swing and temperature
import assert from 'node:assert';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const rootDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function loadIrdbModule(relPath) {
  let code = fs.readFileSync(path.join(rootDir, relPath), 'utf-8');
  code = code.replace(/import\s+harmonyManufacturers\s+from\s+[^;]+;/, 'const harmonyManufacturers = [];');
  code = code.replace(/^import\s*\{\s*t(\s*,\s*tf)?\s*\}\s*from\s*[^;]+;/m,
    'const t = (k, fallback) => fallback ?? k; const tf = (k) => k;');
  code = code.replace(/export\s+(async\s+)?function\s+(\w+)/g, '$1function $2');
  code = code.replace(/export\s+const\s+(\w+)/g, 'var $1');
  code = code.replace(/export\s+let\s+(\w+)/g, 'var $1');
  const context = { console, fetch: null, atob: globalThis.atob, Buffer: globalThis.Buffer, Uint8Array: globalThis.Uint8Array };
  vm.createContext(context);
  vm.runInContext(code, context);
  return context;
}

// A Broadlink IR packet: 0x26, repeat, LE length, values (one byte, or 0 + two bytes BE)
function packet(units, { padInside = 0, padOutside = 0, type = 0x26 } = {}) {
  const data = [];
  for (const u of units) {
    if (u > 255 || u === 0) data.push(0, u >> 8, u & 255);
    else data.push(u);
  }
  data.push(...new Array(padInside).fill(0));
  const len = data.length;
  return Buffer.from([type, 0, len & 255, len >> 8, ...data, ...new Array(padOutside).fill(0)]).toString('base64');
}

// NEC: 9 ms + 4.5 ms header, 32 bits of 560 us, stop mark, then the 0x0d05 gap Broadlink ends with
const NEC_UNITS = [296, 148];
for (let b = 0; b < 32; b++) NEC_UNITS.push(18, b % 3 ? 55 : 18);
NEC_UNITS.push(18, 0x0d05);
const us = u => Math.round((u * 8192) / 269);
const NEC_US = NEC_UNITS.map(us);

function timingsOf(raw) {
  assert.ok(/^F[0-9A-F]+(P[0-9A-F]+S[0-9A-F]+)+$/.test(raw), `Harmony raw format: ${raw.slice(0, 40)}`);
  return [...raw.matchAll(/[PS]([0-9A-F]+)/g)].map(m => parseInt(m[1], 16));
}

const DOCS = {
  'CLIMATE.md': '## Fujitsu\n| Code | Supported Models | Controller |\n| ---- | ---- | ---- |\n| [1280](../codes/climate/1280.json) | AR-RBE1E | Broadlink |\n',
  'MEDIA_PLAYER.md': '## LG\n| Code | Supported Models | Controller |\n| [1000](../codes/media_player/1000.json) | 42LB | Broadlink |\n',
  'FAN.md': '## Dyson\n| Code | Supported Models | Controller |\n| [1000](../codes/fan/1000.json) | AM06 | Broadlink |\n',
  'LIGHT.md': '## Ikea\n| Code | Supported Models | Controller |\n| [1120](../codes/light/1120.json) | Tradfri | Broadlink |\n',
};

for (const relPath of ['android-app/src/irdb.js', 'frontend/src/utils/irdb.js']) {
  console.log(`Testing ${relPath}...`);
  const mod = loadIrdbModule(relPath);

  // 1. Exact timings of a known frame (tick 8192/269 us, LE length, BE long values)
  const nec = packet(NEC_UNITS, { padOutside: 10 });
  const raw = mod.broadlinkToHarmonyRaw(nec);
  assert.ok(raw.startsWith('F9470'), '38 kHz assumed');
  const got = timingsOf(raw);
  assert.deepStrictEqual(got.slice(0, 4), [9014, 4507, 548, 548]);
  assert.strictEqual(got[got.length - 1], 101502);
  assert.deepStrictEqual(got, NEC_US);

  // 2. Padding atob() refuses and Python accepts
  const bare = nec.replace(/=+$/, '');
  // padding at the end
  const full = nec.length % 4 === 0 && !nec.endsWith('=') ? nec : null;
  const variants = [bare + '===', bare + '=', nec + '==', nec + '\n', ` ${nec} `, bare + '*'];
  // a single leftover character after complete groups
  if (full) variants.push(full + 'A');
  for (const variant of variants) {
    const r = mod.broadlinkToHarmonyRaw(variant);
    assert.ok(r, `decoded: ${variant.slice(-8)}`);
    assert.deepStrictEqual(timingsOf(r).slice(0, 4), [9014, 4507, 548, 548]);
  }
  // zero padding inside the declared length is fine, a zero value inside the frame is not
  assert.deepStrictEqual(timingsOf(mod.broadlinkToHarmonyRaw(packet(NEC_UNITS, { padInside: 6 }))), NEC_US);
  const withZero = [...NEC_UNITS.slice(0, 10), 0, ...NEC_UNITS.slice(10)];
  assert.strictEqual(mod.broadlinkToHarmonyRaw(packet(withZero)), '', 'a zero value refuses the packet');
  assert.strictEqual(mod.broadlinkToHarmonyRaw(''), '');
  assert.strictEqual(mod.broadlinkToHarmonyRaw('AAAA'), '');
  assert.strictEqual(mod.broadlinkToHarmonyRaw(packet(NEC_UNITS, { type: 0xb2 })), '', 'an RF packet is not IR');

  // 3. A SmartIR climate file: nested states, an RF row and a raw list
  const climate = JSON.stringify({
    manufacturer: 'Fujitsu', supportedModels: ['AR-RBE1E'], commandsEncoding: 'Base64',
    commands: {
      off: packet([...NEC_UNITS.slice(0, 20), 18, 0x0d05]),
      cool: { auto: { '18': packet([...NEC_UNITS.slice(0, 22), 18, 0x0d05]) }, low: { '20': packet([...NEC_UNITS.slice(0, 24), 18, 0x0d05]) } },
      fan_only: { élevé: { '16': packet([...NEC_UNITS.slice(0, 26), 18, 0x0d05]) } },
      rf: packet(NEC_UNITS, { type: 0xb2 }),
    },
  });
  const rows = mod.parseIrText(climate, 'smartir', 'codes/climate/1280.json');
  assert.deepStrictEqual([...rows.map(r => r.name)], ['Off', 'Cool Auto 18', 'Cool Low 20', 'Fan only Élevé 16', 'Rf']);
  rows.slice(0, 4).forEach(r => { assert.strictEqual(r.meta, 'Broadlink timing (38 kHz)'); assert.ok(r.raw); });
  assert.strictEqual(rows[4].raw, '');
  assert.strictEqual(rows[4].keycode, '', 'a row that cannot be sent has no code to save');
  assert.match(rows[4].meta, /^Not supported/);

  // 3b. The AC picker: each state row knows its mode, fan, swing and temperature
  const pk = n => packet([...NEC_UNITS.slice(0, 20 + 2 * n), 18, 0x0d05]);
  const ac = mod.parseIrText(JSON.stringify({
    commandsEncoding: 'Base64', minTemperature: 16, maxTemperature: 30, operationModes: ['cool', 'heat', 'fan_only'],
    commands: {
      off: pk(0),
      cool: { low: { up: { '16': pk(1), '24': pk(2) } }, high: { up: { '16': pk(3) } } },
      heat: { low: { up: { '16': pk(4), '20.5': pk(5) } } },
      fan_only: { low: pk(6), high: pk(7) },
    },
  }), 'smartir', '');
  const st = name => JSON.parse(JSON.stringify(ac.find(r => r.name === name)?.climate ?? null));
  assert.strictEqual(st('Off'), null, 'Off is no state');
  assert.deepStrictEqual(st('Cool Low Up 24'), { mode: 'cool', fan: 'low', swing: 'up', temp: 24 });
  assert.deepStrictEqual(st('Heat Low Up 20.5'), { mode: 'heat', fan: 'low', swing: 'up', temp: 20.5 });
  assert.deepStrictEqual(st('Fan only High'), { mode: 'fan_only', fan: 'high', swing: '', temp: null });
  const opt = JSON.parse(JSON.stringify(mod.climateOptions(ac)));
  assert.deepStrictEqual(opt, { modes: ['cool', 'heat', 'fan_only'], fans: ['low', 'high'], swings: ['up'], min: 16, max: 24 });
  const pick = sel => [...ac.filter(r => mod.climateMatch(r, sel)).map(r => r.name)];
  assert.deepStrictEqual(pick({ ...opt, modes: ['cool'], fans: ['low'], min: 16, max: 20 }), ['Off', 'Cool Low Up 16'],
    'cool, low fan, 16 to 20: Off and one state');
  assert.deepStrictEqual(pick({ ...opt, modes: ['fan_only', 'heat'], fans: ['high'] }), ['Off', 'Fan only High'],
    'a state without a temperature follows modes and fans only');
  assert.strictEqual(pick(opt).length, ac.length, 'everything offered: every row');
  assert.strictEqual(mod.climateOptions(mod.parseIrText(JSON.stringify({ commands: { off: pk(0), volumeUp: pk(1) } }), 'smartir', '')), null, 'a file without states has no picker');

  // 4. Files for other controllers: nothing decodes, the reason is shown; Raw lists decode
  const xiaomi = mod.parseIrText(JSON.stringify({ supportedController: 'Xiaomi', commandsEncoding: 'Xiaomi',
    commands: { off: 'Z6WPAAAAAAA' } }), 'smartir', '');
  assert.strictEqual(xiaomi[0].raw, '');
  assert.strictEqual(xiaomi[0].keycode, '');
  assert.strictEqual(xiaomi[0].meta, 'Not supported (Xiaomi Xiaomi)');
  const esphome = mod.parseIrText(JSON.stringify({ supportedController: 'ESPHome', commandsEncoding: 'Raw',
    commands: { off: [9000, -4500, 560, -560, 560, -1690, 560, -40000] } }), 'smartir', '');
  assert.strictEqual(esphome[0].meta, 'Raw timing');
  assert.deepStrictEqual(timingsOf(esphome[0].raw), [9000, 4500, 560, 560, 560, 1690, 560, 40000]);

  // 4b. Raw codes as text (ESPHome "[-3478, 879, ...]", LOOKin "9040 -4410 ..."): a leading
  //     space is dropped; rows that cannot be sent stay one per name and name the controller
  const rawText = mod.parseIrText(JSON.stringify({ supportedController: 'LOOKin', commandsEncoding: 'Raw',
    commands: { off: '[-3478, 9000, -4500, 560, -560, 560, -40000]', on: '9000 -4500 560 -1690 560 -40000' } }), 'smartir', '');
  assert.deepStrictEqual(timingsOf(rawText[0].raw), [9000, 4500, 560, 560, 560, 40000]);
  assert.deepStrictEqual(timingsOf(rawText[1].raw), [9000, 4500, 560, 1690, 560, 40000]);
  // two marks or two spaces in a row are one (7032.json has "877, 3464"): marks stay marks
  const sameSign = mod.parseIrText(JSON.stringify({ supportedController: 'ESPHome', commandsEncoding: 'Raw',
    commands: { off: [9000, -4500, 560, -560, 877, 3464, -560, -1000, 560, -40000] } }), 'smartir', '');
  assert.deepStrictEqual(timingsOf(sameSign[0].raw), [9000, 4500, 560, 560, 4341, 1560, 560, 40000]);
  assert.deepStrictEqual(timingsOf(mod.rawFromSignedTimings([9000, 4500, 560, 560])), [9000, 4500, 560, 560],
    'a list with no sign: marks and spaces by position');
  assert.strictEqual(mod.storedCommandBytes('Off', 'F9470P1S2'), 100 + 3 + 2 * 9, 'the code counts twice');
  const dead = mod.parseIrText(JSON.stringify({ supportedController: 'MQTT', commandsEncoding: 'Base64',
    commands: { off: 'zz', on: 'zz', up: 'zz' } }), 'smartir', '');
  assert.deepStrictEqual([...dead.map(r => r.name)], ['Off', 'On', 'Up'], 'rows without a code: one per name');
  assert.strictEqual(dead[0].meta, 'Not supported (MQTT)');

  // 4c. A list of codes sent one after the other is one code; a list with a code that cannot be
  //     sent is a row that cannot be sent
  const list = mod.parseIrText(JSON.stringify({ commandsEncoding: 'Base64',
    commands: { off: [pk(0), pk(1)], bad: [pk(0), 'zz'] } }), 'smartir', '');
  const one = timingsOf(mod.broadlinkToHarmonyRaw(pk(0))), two = timingsOf(mod.broadlinkToHarmonyRaw(pk(1)));
  assert.deepStrictEqual(timingsOf(list[0].raw), [...one, ...(one.length % 2 ? [100000] : []), ...two]);
  assert.strictEqual(list[1].raw, '');

  // 4d. The picker: only for climate files (operationModes), without comment keys, and after the
  //     de-duplication a state whose code an earlier state has is still found
  const media = mod.parseIrText(JSON.stringify({ commandsEncoding: 'Base64',
    commands: { off: pk(0), sources: { HDMI1: pk(1), TV: pk(2) } } }), 'smartir', '');
  assert.strictEqual(mod.climateOptions(media), null, 'a media player file has no picker');
  const same = mod.parseIrText(JSON.stringify({ commandsEncoding: 'Base64', operationModes: ['cool', 'fan_only'],
    commands: { off: pk(0), cool: { low: { left: { '16': pk(1) }, $comment: { '16': pk(2) } } },
      fan_only: { low: { left: { '16': pk(3), '22': pk(3) } } } } }), 'smartir', '');
  const sopt = JSON.parse(JSON.stringify(mod.climateOptions(same)));
  assert.deepStrictEqual(sopt.swings, ['left'], 'no "$comment" swing');
  assert.strictEqual(same.length, 3, 'fan_only 22 has the code of fan_only 16: one row');
  const spick = sel => [...same.filter(r => mod.climateMatch(r, sel)).map(r => r.name)];
  assert.deepStrictEqual(spick({ ...sopt, min: 21, max: 25 }), ['Off', 'Fan only Low Left 16'],
    'the range 21 to 25 finds the row that also stands for fan_only 22');
  assert.deepStrictEqual(spick({ ...sopt, swings: [] }), ['Off'], 'no swing chosen: only Off');

  // 5. JSON that is not a SmartIR file keeps its keys; its metadata keys are no commands
  const pasted = mod.parseIrText(JSON.stringify({ manufacturer: 'X', supportedModels: ['Y'],
    volumeUp: '0000 006d 0022 0002 0157 00ac 0015 0016 0015 0041', tv_power: 'G:Toshiba 32 Bit:(0x20DF10EF)(Repeat)():3' }), 'custom', '');
  assert.deepStrictEqual([...pasted.map(r => r.name)], ['volumeUp', 'tv_power']);
  assert.strictEqual(pasted[0].meta, 'Pronto timing');
  assert.strictEqual(pasted[1].keycode, 'G:Toshiba 32 Bit:(0x20DF10EF)(Repeat)():3', 'a Harmony keycode is kept');
  const hid = mod.parseIrText(JSON.stringify({ home: 'HID:0C:0223', light: 'PLUGIN:hue:on' }), 'custom', '');
  assert.deepStrictEqual([...hid.map(r => r.keycode)], ['HID:0C:0223', 'PLUGIN:hue:on'], 'HID: and PLUGIN: codes are kept');

  // 6. Catalog (docs served from here) and path resolution
  const fetched = [];
  mod.fetch = async (url) => {
    url = String(url);
    fetched.push(url);
    const doc = Object.keys(DOCS).find(d => url.endsWith('/docs/' + d));
    return doc ? { ok: true, text: async () => DOCS[doc] } : { ok: true, text: async () => 'mock content' };
  };
  const entries = await mod.loadIrdSource('smartir');
  assert.deepStrictEqual([...entries.map(e => e.path)].sort(),
    ['codes/climate/1280.json', 'codes/fan/1000.json', 'codes/light/1120.json', 'codes/media_player/1000.json']);
  assert.ok(mod.rankIrdEntries(entries, 'fujitsu').some(m => m.path === 'codes/climate/1280.json'));
  const base = 'https://raw.githubusercontent.com/smartHomeHub/SmartIR/master/';
  for (const [p, src, want] of [
    ['https://github.com/smartHomeHub/SmartIR/blob/master/codes/climate/1280.json', 'smartir', base + 'codes/climate/1280.json'],
    ['https://github.com/smartHomeHub/SmartIR/raw/refs/heads/master/codes/climate/1280.json', 'flipper', base + 'codes/climate/1280.json'],
    ['1280', 'smartir', base + 'codes/climate/1280.json'],
    ['light/1120.json', 'smartir', base + 'codes/light/1120.json'],
    ['fan/1000.json', 'smartir', base + 'codes/fan/1000.json'],
    ['Air_Conditioner/Samsung.ir', 'flipper', mod.FLIPPER_BASE + 'Air_Conditioner/Samsung.ir'],
  ]) {
    await mod.fetchIrdFile(p, src);
    assert.strictEqual(fetched[fetched.length - 1], want, p);
  }
}

// 7. Batch save in pieces under 64 KB (both clients carry the same helper)
const { postBatchPieces } = await import('../frontend/src/api/devices.js');
const legacy = fs.readFileSync(path.join(rootDir, 'android-app/src/api/api_system_remotes.js'), 'utf-8');
const helperSrc = s => s.slice(s.indexOf('export async function postBatchPieces'), s.indexOf('\n}\n', s.indexOf('export async function postBatchPieces')));
assert.strictEqual(helperSrc(legacy.replace(/\r\n/g, '\n')),
  helperSrc(fs.readFileSync(path.join(rootDir, 'frontend/src/api/devices.js'), 'utf-8').replace(/\r\n/g, '\n')));
const cmds = Array.from({ length: 144 }, (_, i) => ({ name: `Cool Auto ${i}`, raw: 'F9470' + 'P2336S119B'.repeat(100), repeats: 3 }));
const bodies = [];
const res = await postBatchPieces(cmds, async piece => {
  const body = JSON.stringify({ deviceId: '7', commands: piece });
  bodies.push(body.length);
  return { ok: true, count: piece.length };
});
assert.ok(bodies.length > 1, 'split');
assert.ok(bodies.every(n => n < 65536), `every body under 64 KB: ${bodies}`);
assert.deepStrictEqual(res, { ok: true, count: 144 });
let calls = 0;
const failed = await postBatchPieces(cmds, async piece => (++calls === 2 ? { ok: false, error: 'Request body too large' } : { ok: true, count: piece.length }));
assert.strictEqual(failed.ok, false);
assert.strictEqual(failed.error, 'Request body too large');
assert.ok(failed.count > 0 && failed.count < 144, 'count says what was saved before the refusal');
assert.strictEqual(calls, 2, 'stops at the first refusal');

console.log('✓ SmartIR import, Broadlink decoding, catalog and batch pieces pass for both UIs.');
