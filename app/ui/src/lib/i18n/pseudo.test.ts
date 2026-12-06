import { describe, expect, it } from 'vitest';
import { isLocale } from './index.svelte';
import { pseudoCatalog, pseudoLocalize } from './pseudo';

describe('pseudo-localisation', () => {
  it('accents, brackets and lengthens a text', () => {
    const pseudo = pseudoLocalize('Save');

    expect(pseudo.startsWith('[')).toBe(true);
    expect(pseudo.endsWith(']')).toBe(true);
    expect(pseudo).not.toBe('Save');
    expect(pseudo).toContain('á');
    // 30% longer than the English text, brackets not counted.
    expect(pseudo.slice(1, -1).length).toBeGreaterThanOrEqual(4 + Math.ceil(4 * 0.3));
  });

  it('keeps placeholders intact', () => {
    expect(pseudoLocalize('{count} activities')).toContain('{count}');
    expect(pseudoLocalize('Something went wrong: {error}')).toContain('{error}');
  });

  it('pseudo-localises the whole English catalogue', () => {
    expect(pseudoCatalog.actions.save).toBe(pseudoLocalize('Save'));
    expect(pseudoCatalog.nav.settings).toBe(pseudoLocalize('Settings'));
    expect(pseudoCatalog.terms.fix_it).not.toBe('Fix it');
    expect(pseudoCatalog.counts.activities.other).toContain('{count}');
  });

  it('is not a selectable locale', () => {
    expect(isLocale('pseudo')).toBe(false);
  });
});
