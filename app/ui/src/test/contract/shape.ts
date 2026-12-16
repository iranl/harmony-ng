import { isRecord } from '../../lib/util/guards';

/**
 * The shape of JSON values: which JSON types appear at each place and which members the objects
 * there carry. The elements of an array are merged under `[]`, and the values of an object keyed
 * by numeric ids (the activities of a button map, for example) under `<id>`, so a real answer and
 * a fixture compare by structure, not by the data they happen to hold.
 */
export interface Shape {
  types: Set<string>;
  members: Map<string, Shape>;
}

/** How a real answer departs from its fixture at one place. */
export interface ShapeMismatch {
  /** `devices[].commands[].name`; empty for the value itself. */
  path: string;
  /** `missing`: in the fixture, never in the answer; `extra`: the other way round. */
  kind: 'missing' | 'extra' | 'type';
  fixture: string;
  real: string;
}

const ID_KEY = /^\d+$/;
const SPREAD_MEMBERS = new Set(['[]', '<id>']);

function jsonType(value: unknown): string {
  if (value === null) return 'null';
  if (Array.isArray(value)) return 'array';
  return typeof value;
}

function emptyShape(): Shape {
  return { types: new Set(), members: new Map() };
}

function addMember(shape: Shape, name: string, value: unknown): void {
  const member = shape.members.get(name) ?? emptyShape();
  shape.members.set(name, addValue(member, value));
}

/** True for an object keyed by numeric ids, whose members are read as `<id>`. */
export function keyedById(value: Record<string, unknown>): boolean {
  const keys = Object.keys(value);
  return keys.length > 0 && keys.every((key) => ID_KEY.test(key));
}

function addValue(shape: Shape, value: unknown): Shape {
  shape.types.add(jsonType(value));
  if (Array.isArray(value)) {
    for (const item of value) addMember(shape, '[]', item);
  } else if (isRecord(value)) {
    const byId = keyedById(value);
    for (const [key, item] of Object.entries(value)) addMember(shape, byId ? '<id>' : key, item);
  }
  return shape;
}

/** The shape of all `values` together: a member counts as present when one of them has it. */
export function shapeOf(...values: unknown[]): Shape {
  return values.reduce<Shape>((shape, value) => addValue(shape, value), emptyShape());
}

function typeList(shape: Shape): string {
  return [...shape.types].sort().join(' | ');
}

/** `devices` then `[]` give `devices[]`; `devices[]` then `name` give `devices[].name`. */
export function memberPath(path: string, member: string): string {
  if (member === '[]') return `${path}[]`;
  return path ? `${path}.${member}` : member;
}

/**
 * Where `real` departs from `fixture`. A type the answer never showed is not reported (the
 * fixture may document a `null` this Hub did not send), and below a missing or extra member
 * nothing more is: the top of the subtree says it.
 */
export function compareShapes(fixture: Shape, real: Shape, path = ''): ShapeMismatch[] {
  const mismatches: ShapeMismatch[] = [];
  if ([...real.types].some((type) => !fixture.types.has(type))) {
    mismatches.push({ path, kind: 'type', fixture: typeList(fixture), real: typeList(real) });
  }
  for (const [name, expected] of fixture.members) {
    const seen = real.members.get(name);
    const where = memberPath(path, name);
    if (seen) mismatches.push(...compareShapes(expected, seen, where));
    // An empty array or id map says nothing of its elements; a non-object has no members.
    else if (!SPREAD_MEMBERS.has(name) && real.types.has('object')) {
      mismatches.push({ path: where, kind: 'missing', fixture: typeList(expected), real: '-' });
    }
  }
  for (const [name, seen] of real.members) {
    if (!fixture.members.has(name)) {
      mismatches.push({
        path: memberPath(path, name),
        kind: 'extra',
        fixture: '-',
        real: typeList(seen),
      });
    }
  }
  return mismatches;
}
