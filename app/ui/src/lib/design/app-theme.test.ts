// @vitest-environment node
/// <reference types="node" />
import { readFileSync } from 'node:fs';
import { describe, expect, it } from 'vitest';
import {
  APP_THEME_TOKENS,
  isAppThemeValue,
  parseAppThemes,
  pluginThemeId,
  sanitizeAppTheme,
} from './app-theme';

// Next to this file, whatever the working folder (Vitest leaves a `?raw` CSS import empty).
const tokens = readFileSync(new URL('./tokens.css', import.meta.url), 'utf8');

describe('app themes', () => {
  it('lets a theme set only tokens that tokens.css defines on :root', () => {
    const root = tokens.slice(
      tokens.indexOf(':root {'),
      tokens.indexOf('}', tokens.indexOf(':root {')),
    );
    for (const name of APP_THEME_TOKENS) expect(root, name).toContain(`${name}:`);
  });

  it.each([
    '#0a0e17',
    '#fff',
    'rgb(10 14 23 / 72%)',
    'rgba(1, 2, 3, 0.5)',
    'hsl(210 40% 20%)',
    '12px',
  ])('takes the value %s', (value) => expect(isAppThemeValue(value)).toBe(true));

  it.each([
    'url(https://example.com/x.png)',
    'image-set(a)',
    'var(--canvas)',
    'xrgb(0 0 0)',
    '#000; background: red',
    '"quoted"',
    '',
    'a'.repeat(65),
    5,
  ])('refuses the value %s', (value) => expect(isAppThemeValue(value)).toBe(false));

  it('keeps known tokens with good values, and drops the rest', () => {
    expect(
      sanitizeAppTheme({
        id: 'ocean',
        name: 'Ocean',
        version: '1.0.0',
        base: 'light',
        tokens: { '--canvas': '#101820', '--font-sans': 'Comic Sans', '--card': 'url(x)' },
      }),
    ).toEqual({
      id: 'ocean',
      name: 'Ocean',
      version: '1.0.0',
      base: 'light',
      tokens: { '--canvas': '#101820' },
    });
    expect(sanitizeAppTheme({ id: '../x', base: 'dark', tokens: {} })).toBeNull();
    expect(sanitizeAppTheme({ id: 'ocean', base: 'sepia', tokens: {} })).toBeNull();
    expect(sanitizeAppTheme({ id: 'ocean', base: 'dark' })).toBeNull();
    expect(sanitizeAppTheme({ id: 'ocean', base: 'dark', tokens: {} })?.name).toBe('ocean');
  });

  it("reads the Hub's list, without entries it cannot use", () => {
    expect(
      parseAppThemes({
        ok: true,
        themes: [{ id: 'ocean', name: 'Ocean', base: 'dark', tokens: {} }, { id: 5 }, null],
      }).map((theme) => theme.id),
    ).toEqual(['ocean']);
    expect(parseAppThemes(null)).toEqual([]);
    expect(parseAppThemes({ themes: 'x' })).toEqual([]);
  });

  it('names the plugin of a preference', () => {
    expect(pluginThemeId('plugin:ocean')).toBe('ocean');
    expect(pluginThemeId('plugin:')).toBeNull();
    expect(pluginThemeId('plugin:a/b')).toBeNull();
    expect(pluginThemeId('dark')).toBeNull();
  });
});
