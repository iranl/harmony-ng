import { describe, expect, it } from 'vitest';
import { hubSettingsFixture } from '../../../test/fixtures/settings';
import { normalizeSource, sourceChange, sourceError, sourceForm } from './source-form';

const saved = { ...hubSettingsFixture, update_repo_default: 'https://example.com/ota4' };

describe('source form', () => {
  it('stores a source without its trailing parts, and the default as empty', () => {
    expect(
      normalizeSource(' https://mirror.example/ota/bin/mips/ ', saved.update_repo_default),
    ).toBe('https://mirror.example/ota');
    expect(normalizeSource('https://example.com/ota4/', saved.update_repo_default)).toBe('');
  });

  it('takes the source of the v3 releases and former org URLs for the official one, as the Hub does', () => {
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota/',
        saved.update_repo_default,
      ),
    ).toBe('');
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/iranl/harmony-ng/ota/',
        saved.update_repo_default,
      ),
    ).toBe('');
    expect(
      normalizeSource(
        'https://raw.githubusercontent.com/iranl/harmony-ng/ota4/',
        'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4',
      ),
    ).toBe('');
  });

  it('opens unchanged on a Hub that stores the default source by its address', () => {
    const stored = { ...saved, update_repo: saved.update_repo_default };
    expect(sourceForm(stored).update_repo).toBe('');
    expect(sourceChange('', stored)).toBeNull();
    expect(sourceChange('https://example.com/ota4/', stored)).toBeNull();
    expect(sourceChange(' https://mirror.example/ota/ ', stored)).toBe(
      'https://mirror.example/ota',
    );
  });

  it('reads the daily update check as on when the Hub does not report it', () => {
    expect(sourceForm(saved).auto_update_check).toBe(true);
    expect(sourceForm({ ...saved, auto_update_check: false }).auto_update_check).toBe(false);
  });

  it('refuses a source the Hub would refuse or cut', () => {
    expect(sourceError('')).toBeUndefined();
    expect(sourceError('https://mirror.example/ota')).toBeUndefined();
    for (const source of ['ftp://mirror.example', 'https://mirror.example/a b', 'https://"x"']) {
      expect(sourceError(source), source).toBe('hub_page.source_invalid');
    }
    expect(sourceError(`https://mirror.example/${'a'.repeat(240)}`)).toBe(
      'hub_page.source_invalid',
    );
  });
});
