// Legacy web UI, virtual remote editor: in edit mode a button dragged onto another slot swaps
// with the button there, or moves to an empty slot; the layout is saved locally and redrawn.
// A press without movement still opens the slot editor, and the click that follows a drop does
// not. Outside edit mode the grid takes no drag.
// Runs in Node with a stand-in DOM: no browser, no Hub. The stand-in has no layout, so the slot
// under the pointer is chosen by the test (document.elementsFromPoint reads clientX as a slot).
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker, FakeNode } from './webui_fake_dom.mjs';

installFakeDom();
await allowJsonImports();

// What the drag code needs from the DOM beyond the stand-in
if (!FakeNode.prototype.closest) {
  FakeNode.prototype.closest = function (sel) {
    for (let n = this; n; n = n.parentNode) if (n.matches && n.matches(sel)) return n;
    return null;
  };
}
if (!FakeNode.prototype.contains) {
  FakeNode.prototype.contains = function (other) {
    for (let n = other; n; n = n.parentNode) if (n === this) return true;
    return false;
  };
}
FakeNode.prototype.setPointerCapture = function () {};
FakeNode.prototype.releasePointerCapture = function () {};

const { RemoteEngineViews } = await import('../android-app/src/remote/engine_views.js');

const t = makeChecker('Web UI remote editor: drag to reorder buttons');

const B = (label) => ({ deviceId: '7', command: label, label, variant: '' });

function makeEngine(editMode = true) {
  const grid = Array(40).fill(null);
  grid[0] = B('PWR'); grid[2] = B('HOME'); grid[23] = B('SUB');
  const engine = Object.create(RemoteEngineViews.prototype);
  Object.assign(engine, {
    editMode,
    activeLayout: { grid },
    currentScope: 'activity',
    currentTarget: { id: '1' },
    isButtonValid: b => !!(b && b.command),
    triggerHaptic: async () => {},
    redraws: 0,
    opened: [],
  });
  engine.updateDOM = () => { engine.redraws++; engine.container = engine.renderRemoteGrid(); };
  engine.openSlotEditorModal = (btn, slot) => { engine.opened.push(slot); };
  engine.container = engine.renderRemoteGrid();
  return engine;
}

const slotEl = (engine, i) => engine.container.querySelector(`[data-slot="${i}"]`);
const point = (slot) => ({ clientX: slot, clientY: 0 });
globalThis.document.elementsFromPoint = (x) => {
  const n = currentEngine && slotEl(currentEngine, x);
  return n ? [n] : [];
};
let currentEngine = null;

// Press on slot `from`, move far enough, release over slot `to` (null: outside the grid)
async function drag(engine, from, to) {
  currentEngine = engine;
  const grid = engine.container;
  const src = slotEl(engine, from);
  const base = { pointerId: 1, button: 0 };
  await grid.fire('pointerdown', { ...base, target: src, ...point(from) });
  await grid.fire('pointermove', { ...base, target: src, clientX: to ?? 99, clientY: 40 });
  await grid.fire('pointerup', { ...base, target: src, clientX: to ?? 99, clientY: 40 });
}

await t.check('a button dropped on another button swaps with it', async () => {
  const e = makeEngine();
  await drag(e, 2, 23);
  assert.equal(e.activeLayout.grid[23].label, 'HOME');
  assert.equal(e.activeLayout.grid[2].label, 'SUB');
  assert.equal(e.activeLayout.grid[23].id, 'btn_4_3');
  assert.equal(e.activeLayout.grid[2].id, 'btn_0_2');
  assert.equal(e.redraws, 1);
});

await t.check('a button dropped on an empty slot moves there', async () => {
  const e = makeEngine();
  await drag(e, 2, 34);
  assert.equal(e.activeLayout.grid[34].label, 'HOME');
  assert.equal(e.activeLayout.grid[2], null);
  const saved = JSON.parse(localStorage.getItem('harmony_layout_activity_1'));
  assert.equal(saved.grid[34].label, 'HOME');
  assert.equal(saved.grid[2], null);
});

await t.check('the click that follows a drop does not open the editor', async () => {
  const e = makeEngine();
  await drag(e, 2, 34);
  await slotEl(e, 34).fire('click', { target: slotEl(e, 34) });
  assert.deepEqual(e.opened, []);
  // the next tap is a tap again
  await slotEl(e, 34).fire('click', { target: slotEl(e, 34) });
  assert.deepEqual(e.opened, [34]);
});

await t.check('a press without movement is a tap: no move, the editor opens', async () => {
  const e = makeEngine();
  currentEngine = e;
  const src = slotEl(e, 2);
  await e.container.fire('pointerdown', { pointerId: 1, button: 0, target: src, clientX: 2, clientY: 0 });
  await e.container.fire('pointermove', { pointerId: 1, button: 0, target: src, clientX: 5, clientY: 3 });
  await e.container.fire('pointerup', { pointerId: 1, button: 0, target: src, clientX: 5, clientY: 3 });
  assert.equal(e.activeLayout.grid[2].label, 'HOME');
  assert.equal(e.redraws, 0);
  await src.fire('click', { target: src });
  assert.deepEqual(e.opened, [2]);
});

await t.check('a drop outside the grid, or on the same slot, changes nothing', async () => {
  const e = makeEngine();
  await drag(e, 2, null);
  await drag(e, 2, 2);
  assert.equal(e.activeLayout.grid[2].label, 'HOME');
  assert.equal(e.redraws, 0);
});

await t.check('an empty slot cannot be dragged', async () => {
  const e = makeEngine();
  await drag(e, 5, 23);
  assert.equal(e.activeLayout.grid[5], null);
  assert.equal(e.activeLayout.grid[23].label, 'SUB');
});

await t.check('outside edit mode the grid takes no drag', async () => {
  const e = makeEngine(false);
  assert.ok(!(e.container.listeners.pointerdown || []).length);
});

t.finish();
