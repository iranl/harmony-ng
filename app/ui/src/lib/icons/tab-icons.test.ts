import { describe, expect, it } from 'vitest';
import { tabIcons } from './tab-icons';

describe('tabIcons', () => {
  it('gives every tab a regular and a different fill icon', () => {
    for (const [tab, icon] of Object.entries(tabIcons)) {
      expect(icon.regular.length, tab).toBeGreaterThan(0);
      expect(icon.fill.length, tab).toBeGreaterThan(0);
      expect(icon.fill, tab).not.toEqual(icon.regular);
      for (const d of [...icon.regular, ...icon.fill]) expect(d, tab).toMatch(/^M[\d.,]+.*Z$/);
    }
  });
});
