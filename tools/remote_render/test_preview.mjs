// Run after tools/remote_render/build.sh --wasm [DIR]. No browser or Hub needed.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const dir = resolve(process.argv[2] || 'build/tmp/remote-render/web');
const built = name => pathToFileURL(resolve(dir, name));
const { default: create } = await import(built('remote_render.js'));
const { render, hitTest, loadTheme } = await import(built('remote_preview.js'));
const binary = await readFile(built('remote_render.wasm'));
const renderer = await create({
  locateFile: () => 'data:application/wasm;base64,' + binary.toString('base64'),
  print: () => {},
});
renderer.FS.mkdirTree('/r/data');
renderer.FS.writeFile('/r/data/remote_rf_config.json', JSON.stringify({
  activities: [{ id: '1', name: 'Movies', devs: [0, 1, 2] }, { id: '2', name: 'Music' }],
  devices: [{ id: '1', name: 'Apple TV' }, { id: '2', name: 'AVR' }, { id: '3', name: 'Projector' }],
}));

// Delegate rendering and hit testing to the shipped preview. Only the pixel sink is a stub.
globalThis.ImageData ??= class {
  constructor(data, width, height) { this.data = data; this.width = width; this.height = height; }
};
let pixels;
const ctx = {
  putImageData(image) {
    assert.equal(image.data.length, 240 * 320 * 4);
    pixels = image.data;
  },
};
const canvas = { getContext() { return ctx; } };
const draw = view => render(renderer, canvas, { view, active: '1', layout: 'list' });
const hit = y => hitTest(renderer, 120, y);

assert.equal(draw('activities').homePageSize, 5);
assert.deepEqual(hit(60), { activity: '1' });
assert.deepEqual(hit(115), { activity: '2' });
for (const x of [-1, 240]) assert.equal(hitTest(renderer, x, 60), null);
draw('commands');
// Three 40 px device rows end 8 px above the 14 px gesture handle.
for (let i = 0; i < 3; i++) {
  for (const y of [178 + 40 * i, 217 + 40 * i])
    assert.deepEqual(hit(y), { device: i }, 'overview row at y=' + y);
}
for (const y of [177, 298, 305, 306, 319]) assert.equal(hit(y), null, 'inactive pixel at y=' + y);

for (const view of ['menu', 'link', 'hint', 'sync', 'switching', 'power-off', 'ota', 'charging']) {
  draw('activities');
  draw(view);
  assert.equal(hit(60), null, view + ' must cover the activity beneath it');
}
draw('devices');
assert.deepEqual(hit(60), { device: 0 });
draw('activities');
assert.deepEqual(hit(60), { activity: '1' });
// A saved type size changes the rows, a language switch changes the title.
const normal = pixels;
const pitch = 240 * 4;
const changed = (first, end) =>
  pixels.subarray(first * pitch, end * pitch).some((v, i) => v !== normal[first * pitch + i]);
render(renderer, canvas, { view: 'activities', active: '1', layout: 'list', fontSize: 'large' });
assert.ok(changed(40, 320), 'text size must reach the activity list');
render(renderer, canvas, { view: 'activities', active: '1', layout: 'list', language: 'de' });
assert.ok(changed(0, 35), 'language must reach the heading');
draw('activities');
assert.ok(!changed(0, 320), 'the default settings must restore the original frame');
console.log('Preview checks passed for hit targets, overlays, type size and language.');

// Two palette requests share one fetch for their base. A standalone
// export needs only its own archive. Build just the tar fields writeTar reads.
const requests = [];
const fetchBefore = globalThis.fetch;
try {
  globalThis.fetch = async url => {
    const name = new URL(url).pathname.split('/').pop().replace(/\.tar$/, '');
    requests.push(name);
    const assets = { aurora: 'colourful', dusk: 'colourful', invalid: '../private' }[name];
    const manifest = Buffer.from(JSON.stringify({ name, assets }));
    const tar = Buffer.alloc(2048);
    tar.write('theme.json');
    tar.write(manifest.length.toString(8).padStart(11, '0'), 124);
    manifest.copy(tar, 512);
    return { ok: true, arrayBuffer: async () => tar.buffer };
  };
  const results = await Promise.all(['aurora', 'dusk'].map(name => loadTheme(renderer, name)));
  assert.deepEqual(results, [true, true]);
  assert.equal(await loadTheme(renderer, 'colourful'), true);
  assert.equal(await loadTheme(renderer, 'standalone'), true);
  assert.equal(await loadTheme(renderer, 'invalid'), false);
  assert.deepEqual(requests.sort(), ['aurora', 'colourful', 'dusk', 'invalid', 'standalone']);
} finally {
  globalThis.fetch = fetchBefore;
}
console.log('Palette checks passed for shared artwork, standalone packs and sibling paths.');
