// Legacy web UI, virtual remote editor: in edit mode a button dragged onto another slot swaps
// with the button there, or moves to an empty slot; the layout is saved locally and redrawn.
// A press without movement still opens the slot editor, and the click that follows a drop does
// not. The pointer rules: only the left button, a second finger does not take over the drag, a
// cancel or a lost capture ends only its own pointer's drag, a mouse released where the grid did
// not see it ends the drag at its next move, a drop after the page changed (its layout, or the
// activity whose layout is still loading) moves nothing, and a click during a drag is no tap.
// Outside edit mode the grid takes no drag.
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

const fire = (e, name, id, slot, extra = {}) =>
  e.container.fire(name, { pointerId: id, button: 0, pointerType: 'touch', buttons: 1,
                           target: slotEl(e, slot), clientX: slot, clientY: 40, ...extra });

await t.check('only the left mouse button drags', async () => {
  const e = makeEngine();
  currentEngine = e;
  await fire(e, 'pointerdown', 1, 2, { button: 2, clientY: 0 });
  await fire(e, 'pointermove', 1, 34);
  await fire(e, 'pointerup', 1, 34);
  assert.equal(e.activeLayout.grid[2].label, 'HOME');
  assert.equal(e.redraws, 0);
});

await t.check('a second finger does not take over the drag', async () => {
  const e = makeEngine();
  currentEngine = e;
  const first = slotEl(e, 2);
  await fire(e, 'pointerdown', 1, 2, { clientY: 0 });
  await fire(e, 'pointermove', 1, 30);
  await fire(e, 'pointerdown', 2, 23, { clientY: 0 });   /* another finger, or the palm */
  await fire(e, 'pointermove', 2, 10);
  await fire(e, 'pointercancel', 2, 10);                 /* its cancel is not the drag's */
  await fire(e, 'pointerup', 2, 10);
  assert.ok(first.classList.contains('dragging'), 'the first finger still drags');
  await fire(e, 'pointerup', 1, 34);
  assert.equal(e.activeLayout.grid[34].label, 'HOME');
  assert.equal(e.activeLayout.grid[23].label, 'SUB');
  assert.equal(e.redraws, 1);
});

await t.check('a cancel or a lost capture ends the drag without a move', async () => {
  for (const ending of ['pointercancel', 'lostpointercapture']) {
    const e = makeEngine();
    currentEngine = e;
    const src = slotEl(e, 2);
    await fire(e, 'pointerdown', 1, 2, { clientY: 0 });
    await fire(e, 'pointermove', 1, 34);
    await fire(e, ending, 1, 34);
    assert.ok(!src.classList.contains('dragging'), ending);
    assert.equal(src.style.transform, '', ending);
    await fire(e, 'pointerup', 1, 34);
    assert.equal(e.activeLayout.grid[2].label, 'HOME', ending);
    assert.equal(e.redraws, 0, ending);
  }
});

await t.check('a mouse released unseen: the next move ends the drag, a click is a click', async () => {
  const e = makeEngine();
  currentEngine = e;
  const mouse = { pointerType: 'mouse' };
  await fire(e, 'pointerdown', 1, 0, { ...mouse, clientY: 0 });
  await fire(e, 'pointermove', 1, 3, { ...mouse, clientY: 1 });  /* under the threshold */
  /* released outside the grid: no pointerup here; back over the grid, no button pressed */
  await fire(e, 'pointermove', 1, 30, { ...mouse, buttons: 0 });
  assert.ok(!slotEl(e, 0).classList.contains('dragging'));
  await slotEl(e, 34).fire('click', { target: slotEl(e, 34) });
  assert.equal(e.activeLayout.grid[0].label, 'PWR');
  assert.equal(e.activeLayout.grid[34], null);
  assert.deepEqual(e.opened, [34], 'the slot editor opens');
});

await t.check('the click after a drop on an empty slot is not a tap', async () => {
  const e = makeEngine();
  await drag(e, 2, 34);
  await slotEl(e, 2).fire('click', { target: slotEl(e, 2) });   /* the slot left empty */
  assert.deepEqual(e.opened, []);
  await slotEl(e, 2).fire('click', { target: slotEl(e, 2) });
  assert.deepEqual(e.opened, [2]);
});

await t.check('a drop after the page changed under the drag moves nothing', async () => {
  const e = makeEngine();
  currentEngine = e;
  await fire(e, 'pointerdown', 1, 2, { clientY: 0 });
  await fire(e, 'pointermove', 1, 34);
  const old = e.activeLayout;
  const other = Array(40).fill(null);
  other[2] = B('OTHER2'); other[34] = B('OTHER34');
  e.activeLayout = { grid: other };                         /* another activity's layout */
  await fire(e, 'pointerup', 1, 34);
  assert.equal(old.grid[2].label, 'HOME');
  assert.equal(other[2].label, 'OTHER2');
  assert.equal(other[34].label, 'OTHER34');
});

await t.check('a drop while the next activity\'s layout loads saves nothing under its key', async () => {
  const e = makeEngine();
  currentEngine = e;
  localStorage.removeItem('harmony_layout_activity_2');
  await fire(e, 'pointerdown', 1, 2, { clientY: 0 });
  await fire(e, 'pointermove', 1, 34);
  e.currentTarget = { id: '2' };   /* render() names activity 2, its layout not loaded yet */
  await fire(e, 'pointerup', 1, 34);
  assert.equal(localStorage.getItem('harmony_layout_activity_2'), null);
  assert.equal(e.activeLayout.grid[2].label, 'HOME');
  assert.equal(e.redraws, 0);
});

await t.check('a click while a button is dragged is not a tap; a redraw clears it', async () => {
  const e = makeEngine();
  currentEngine = e;
  await fire(e, 'pointerdown', 1, 2, { clientY: 0 });
  await fire(e, 'pointermove', 1, 30);
  await slotEl(e, 23).fire('click', { target: slotEl(e, 23) });   /* Enter, another finger */
  await slotEl(e, 34).fire('click', { target: slotEl(e, 34) });   /* an empty slot */
  assert.deepEqual(e.opened, []);
  e.updateDOM();                    /* a redraw ends the drag without its pointerup */
  await slotEl(e, 23).fire('click', { target: slotEl(e, 23) });
  assert.deepEqual(e.opened, [23]);
});

await t.check('a failed save still redraws the grid', async () => {
  const e = makeEngine();
  const setItem = localStorage.setItem;
  localStorage.setItem = () => { throw new Error('quota'); };
  try {
    await drag(e, 2, 34).catch(() => {});
  } finally {
    localStorage.setItem = setItem;
  }
  assert.equal(e.redraws, 1);
});

await t.check('outside edit mode the grid takes no drag', async () => {
  const e = makeEngine(false);
  assert.ok(!(e.container.listeners.pointerdown || []).length);
});

t.finish();
