/// <reference types="node" />
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { describe, expect, it } from 'vitest';

const tokens = readFileSync(resolve(process.cwd(), 'src/lib/design/tokens.css'), 'utf8');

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
