/**
 * install_hub.py's message keys against the window's texts (`script` in the catalogues): every key
 * the script can send has a text, every text a key, and a text uses only the params the script
 * sends with it. Read from the script's source, so a new or renamed key fails here, not on screen.
 */
/// <reference types="node" />
// Read with Node, not imported: the dev server serves files of app/ only.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import en from './i18n/locales/en';

const source = readFileSync(join(__dirname, '../../../../tools/install_hub.py'), 'utf8');

const KEY =
  /^(?:detect|wifi|root|backup|kernel6|deploy|verify|prompt|error|hint|stop)\.[a-z0-9_]+$/;
const OPEN = '([{';
const CLOSE = ')]}';

interface Literal {
  start: number;
  value: string;
}

/** The string literals of Python source, and for each the span of its innermost brackets. */
function scan(code: string): { literal: Literal; group: [number, number] }[] {
  const literals: Literal[] = [];
  const groups: [number, number][] = [];
  const open: number[] = [];
  for (let i = 0; i < code.length; i++) {
    const c = code[i];
    if (c === '#') {
      i = code.indexOf('\n', i);
      if (i < 0) break;
    } else if (c === '"' || c === "'") {
      const quote = code.startsWith(c.repeat(3), i) ? c.repeat(3) : c;
      let end = i + quote.length;
      while (!code.startsWith(quote, end)) end += code[end] === '\\' ? 2 : 1;
      literals.push({ start: i, value: code.slice(i + quote.length, end) });
      i = end + quote.length - 1;
    } else if (OPEN.includes(c)) {
      open.push(i);
    } else if (CLOSE.includes(c)) {
      groups.push([open.pop() ?? 0, i]);
    }
  }
  return literals.map((literal) => {
    const inside = groups.filter(([from, to]) => from < literal.start && literal.start < to);
    const group = inside.reduce((a, b) => (b[1] - b[0] < a[1] - a[0] ? b : a), [0, code.length]);
    return { literal, group };
  });
}

/** Each key of the script, with the params its text call (or question pattern) gives. */
function scriptKeys(): Map<string, Set<string>> {
  const scanned = scan(source);
  const keys = new Map<string, Set<string>>();
  for (const { literal, group } of scanned) {
    if (!KEY.test(literal.value)) continue;
    const params = keys.get(literal.value) ?? new Set<string>();
    for (const other of scanned) {
      if (other.literal.start < group[0] || other.literal.start > group[1]) continue;
      // a template's fields, a question pattern's named groups
      for (const [, field, group] of other.literal.value.matchAll(/\{(\w+)\}|\(\?P<(\w+)>/g)) {
        params.add(field ?? group);
      }
    }
    keys.set(literal.value, params);
  }
  return keys;
}

function windowTexts(): Map<string, string> {
  return new Map(
    Object.entries(en.script).flatMap(([group, texts]) =>
      Object.entries(texts).map(([name, text]) => [`${group}.${name}`, text] as const),
    ),
  );
}

describe('install_hub.py’s texts', () => {
  const keys = scriptKeys();
  const texts = windowTexts();

  it('finds the script’s keys', () => {
    expect(keys.get('root.done')).toEqual(new Set(['ip']));
    expect(keys.get('prompt.firmware_update')).toEqual(new Set(['version']));
    expect(keys.get('prompt.method_usb')).toEqual(new Set());
    expect(keys.size).toBeGreaterThan(80);
  });

  it('has a window text for every key the script sends, and no other', () => {
    expect([...texts.keys()].sort()).toEqual([...keys.keys()].sort());
  });

  it('fills a text only with params the script sends', () => {
    for (const [key, text] of texts) {
      const used = [...text.matchAll(/\{(\w+)\}/g)].map(([, name]) => name);
      for (const name of used) expect(keys.get(key), `${key} {${name}}`).toContain(name);
    }
  });
});
