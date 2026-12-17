// @vitest-environment node
/// <reference types="node" />
import { readFileSync } from 'node:fs';
import { describe, expect, it } from 'vitest';

// Next to this file, whatever the working folder (Vitest leaves a `?raw` CSS import empty).
const tokens = readFileSync(new URL('./tokens.css', import.meta.url), 'utf8');

/** The declarations of the first block that opens with `selector {`, as sorted lines. */
function declarations(selector: string): string[] {
  const start = tokens.indexOf(`${selector} {`);
  expect(start, `${selector} block`).toBeGreaterThanOrEqual(0);
  const body = tokens.slice(tokens.indexOf('{', start) + 1, tokens.indexOf('}', start));
  return body
    .split(';')
    .map((line) => line.replace(/\/\*[\s\S]*?\*\//g, '').trim())
    .filter(Boolean)
    .sort();
}

describe('tokens.css', () => {
  it('keeps the first-paint light palette equal to the light theme', () => {
    const theme = declarations("[data-theme='light']");
    expect(theme.length).toBeGreaterThan(20);
    expect(declarations(':root:not([data-theme])')).toEqual(theme);
  });

  it('dims the page behind sheets and dialogs in both themes', () => {
    /** The value of `--name` in the block, as numbers: the channels of `#rrggbb` or `rgb(r g b / a%)`. */
    const channels = (selector: string, name: string): number[] => {
      const value = declarations(selector)
        .find((line) => line.startsWith(`${name}:`))!
        .slice(name.length + 1)
        .trim();
      if (value.startsWith('#'))
        return [1, 3, 5].map((at) => parseInt(value.slice(at, at + 2), 16));
      return value.match(/[\d.]+/g)!.map(Number);
    };
    const brightness = (values: number[]) => values[0]! + values[1]! + values[2]!;
    for (const selector of [':root', "[data-theme='light']"]) {
      const scrim = channels(selector, '--scrim');
      // The theme's darkest colour (the canvas in dark, the text in light): it dims the page.
      const darkest = Math.min(
        brightness(channels(selector, '--canvas')),
        brightness(channels(selector, '--text')),
      );
      expect(brightness(scrim)).toBeLessThanOrEqual(darkest);
      expect(scrim[3]).toBeGreaterThanOrEqual(30);
    }
  });
});
