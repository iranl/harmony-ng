import { describe, expect, it } from 'vitest';
import { moveItem } from './list';

describe('moveItem', () => {
  it('moves one item and leaves the list it was given as it was', () => {
    const list = ['a', 'b', 'c'];

    expect(moveItem(list, 2, 0)).toEqual(['c', 'a', 'b']);
    expect(moveItem(list, 0, 1)).toEqual(['b', 'a', 'c']);
    expect(list).toEqual(['a', 'b', 'c']);
  });

  it('changes nothing for a move off either end', () => {
    expect(moveItem(['a', 'b'], 0, -1)).toEqual(['a', 'b']);
    expect(moveItem(['a', 'b'], 1, 2)).toEqual(['a', 'b']);
  });
});
