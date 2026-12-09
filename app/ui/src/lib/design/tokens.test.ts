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
});
