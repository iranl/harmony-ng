import { describe, expect, it } from 'vitest';
import { partLabel } from './parts';

describe('partLabel', () => {
  it('names a part of the backup, and one it does not know by its key', () => {
    expect(partLabel('ha_icons')).toBe('Home Assistant icons');
    expect(partLabel('remote_slot2_map')).toContain('2');
    expect(partLabel('something_new')).toBe('something_new');
  });
});
