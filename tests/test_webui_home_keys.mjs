// Both web UIs' remote key editors draw the home control keys where the remote sends them (#825):
// Ha1, Ha2 (KEY_PROG1, KEY_PROG2, codes 0x0FF2, 0x0FF3) are Light 1 and Light 2 on the left,
// Ha3, Ha4 (0x0FF4, 0x0FF5) Plug 1 and Plug 2 on the right. A Companion's Light 2 sends Ha2.
// Runs in Node with a stand-in DOM and a stubbed fetch: no browser, no Hub.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
console.warn = () => {}; // the renderer is not in this build: it warns once, after the checks
globalThis.fetch = async (url) => {
  const reply = String(url).includes('/api/devices') ? { devices: [] } : { activities: {}, devices: {} };
  return new Response(JSON.stringify(reply), { status: 200 });
};

const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');

const t = makeChecker('Web UI home control keys');
const HOME_KEYS = ['Ha1', 'Ha2', 'Ha3', 'Ha4'];

await t.check('new UI: Light 1, Light 2 on the left, Plug 1, Plug 2 on the right', async () => {
  const editor = createButtonEditor();
  body.appendChild(editor.element);
  await editor.load(1);
  const keys = [...editor.element.walk()].filter(n => HOME_KEYS.includes(n.getAttribute?.('data-key')));
  const drawn = Object.fromEntries(keys.map((g) => {
    const rect = g.children.find(c => c.tagName === 'rect');
    return [g.getAttribute('data-key'), {
      x: Number(rect.getAttribute('x')),
      y: Number(rect.getAttribute('y')),
      name: g.getAttribute('aria-label').split(':')[0],
    }];
  }));
  assert.deepEqual(HOME_KEYS.map(id => drawn[id].name), ['Light 1', 'Light 2', 'Plug 1', 'Plug 2']);
  assert.ok(drawn.Ha1.x === drawn.Ha2.x && drawn.Ha1.y < drawn.Ha2.y, 'Light 2 is not under Light 1');
  assert.ok(drawn.Ha3.x === drawn.Ha4.x && drawn.Ha3.y < drawn.Ha4.y, 'Plug 2 is not under Plug 1');
  assert.ok(drawn.Ha1.y === drawn.Ha3.y && drawn.Ha1.x < drawn.Ha3.x, 'Plug 1 is not right of Light 1');
  editor.element.remove();
});

await t.check('legacy UI: both pictures put Light 2 under Light 1 and Plug 1 right of it', () => {
  const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
  const hotspots = [...html.matchAll(/<button[^>]*?left:([\d.]+)%;top:([\d.]+)%[^>]*?data-btn="(Ha\d)"[^>]*?data-i18n-title="(\w+)"/g)]
    .map(([, left, top, id, title]) => ({ left: Number(left), top: Number(top), id, title }));
  assert.equal(hotspots.length, 8, 'not two pictures of four home keys');
  for (let i = 0; i < hotspots.length; i += 4) {
    const spot = Object.fromEntries(hotspots.slice(i, i + 4).map(s => [s.id, s]));
    assert.deepEqual(HOME_KEYS.map(id => spot[id].title), ['btn_light_1', 'btn_light_2', 'btn_socket_1', 'btn_socket_2']);
    assert.ok(spot.Ha1.left === spot.Ha2.left && spot.Ha1.top < spot.Ha2.top, 'Light 2 is not under Light 1');
    assert.ok(spot.Ha3.left === spot.Ha4.left && spot.Ha3.top < spot.Ha4.top, 'Plug 2 is not under Plug 1');
    assert.ok(spot.Ha1.top === spot.Ha3.top && spot.Ha1.left < spot.Ha3.left, 'Plug 1 is not right of Light 1');
  }
});

t.finish();
