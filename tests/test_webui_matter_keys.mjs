import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, buttonByText } from './webui_fake_dom.mjs';
import { activityOverride, installMatterFixture } from './matter_fixture.mjs';

const {body} = installFakeDom();
await allowJsonImports();
const { createButtonEditor } = await import('../frontend/src/views/setup/remote-buttons.js');

const state = installMatterFixture();
state.map.activities['5'] = { Ha2: structuredClone(activityOverride) };
const editor = createButtonEditor();
body.appendChild(editor.element);
await editor.load(1);
const select = [...editor.element.walk()].find(n => n.tagName === 'select' && n.options.some(o => o.value === 'matter:1'));
assert.ok(select);
assert.match(select.options.find(o => o.value === 'matter:1').textContent,/Curtains/);
select.value = 'matter:1';
await select.fire('change');
await buttonByText(editor.element,'Save to Hub').fire('click');
assert.equal(state.writes.length,1);
assert.ok(Object.values(state.map.activities['-1']).some(b => b.command === 'Button2' && b.deviceId === '42'));
assert.deepEqual(state.map.activities['5'].Ha2, activityOverride);
console.log('Browser Matter assignment saved and existing activity override preserved.');
