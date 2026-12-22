import { describe, expect, it } from 'vitest';
import { compareShapes, shapeOf } from './shape';

describe('compareShapes', () => {
  it('finds nothing between answers of the same structure', () => {
    const fixture = { devices: [{ id: '1', name: 'TV' }], activities: { '12': { label: 'A' } } };
    const real = {
      devices: [
        { id: '7', name: 'Amp' },
        { id: '8', name: 'Player' },
      ],
      activities: { '3': { label: 'B' }, '4': { label: 'C' } },
    };
    expect(compareShapes(shapeOf(fixture), shapeOf(real))).toEqual([]);
  });

  it('reports missing, extra and differently typed members by path', () => {
    const fixture = { ok: true, devices: [{ id: '1', icon: 'tv', delay: 500 }] };
    const real = {
      ok: true,
      devices: [
        { id: 1, delay: 500, ports: [1] },
        { id: 2, delay: null },
      ],
    };
    expect(compareShapes(shapeOf(fixture), shapeOf(real))).toEqual([
      { path: 'devices[].id', kind: 'type', fixture: 'string', real: 'number' },
      { path: 'devices[].icon', kind: 'missing', fixture: 'string', real: '-' },
      { path: 'devices[].delay', kind: 'type', fixture: 'number', real: 'null | number' },
      { path: 'devices[].ports', kind: 'extra', fixture: '-', real: 'array' },
    ]);
  });

  it('counts a member present when one element has it, and ignores types the answer lacks', () => {
    const fixture = { name: null, slots: [{ remote: 'touch' }] };
    const real = { name: 'Hub', slots: [{}, { remote: 'touch' }] };
    expect(compareShapes(shapeOf(fixture), shapeOf(real))).toEqual([
      { path: 'name', kind: 'type', fixture: 'null', real: 'string' },
    ]);
    expect(
      compareShapes(shapeOf({ name: null }, { name: 'Hub' }), shapeOf({ name: 'Hub' })),
    ).toEqual([]);
  });

  it('says nothing of the elements of an empty array, and reports the ones a fixture lacks', () => {
    expect(compareShapes(shapeOf({ list: [{ id: 1 }] }), shapeOf({ list: [] }))).toEqual([]);
    expect(compareShapes(shapeOf({ list: [] }), shapeOf({ list: [{ id: 1 }] }))).toEqual([
      { path: 'list[]', kind: 'extra', fixture: '-', real: 'object' },
    ]);
  });
});
