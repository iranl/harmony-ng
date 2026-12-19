// Legacy web UI: an <input> is always :empty, so a rule that hides the empty children of a row
// must leave fields out. It hid the name field of a Bluetooth macro, and no macro could be saved
// (#620). Static check of the page and of every style sheet it loads: no browser, no Hub.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const root = new URL('../android-app/', import.meta.url);
const read = path => readFileSync(new URL(path, root), 'utf8');

assert.match(read('index.html'), /id="btSaveCommandName"/, 'the macro name field is gone from index.html');

const main = read('src/style.css');
const sheets = [...main.matchAll(/@import\s+(?:url\()?["']\.\/([^"']+)["']/g)].map(m => `src/${m[1]}`);
assert.ok(sheets.includes('src/css/components.css'), `the imports of style.css are not read: ${sheets}`);

let hiding = 0;
for (const [sheet, css] of [['src/style.css', main], ...sheets.map(s => [s, read(s)])]) {
  const rules = css.replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/([^{}]+)\{([^{}]*)\}/g);
  for (const [, selectors, body] of rules) {
    if (!/display:\s*none|visibility:\s*(hidden|collapse)/.test(body)) continue;
    // :not(a, b) means :not(a):not(b); written out, a comma only separates selectors
    const single = selectors.replace(/:not\(([^()]*)\)/g, (_, list) => list.split(',').map(x => `:not(${x.trim()})`).join(''));
    for (const selector of single.split(',')) {
      const child = selector.trim().split(/[\s>+~]+/).pop(); // what the rule hides, not its row
      if (!/:empty\b/.test(child)) continue;
      hiding++;
      for (const field of ['input', 'textarea', 'select']) {
        assert.ok(child.includes(`:not(${field})`), `${sheet}: "${selector.trim()}" hides an empty <${field}>`);
      }
    }
  }
}
assert.ok(hiding > 0, 'no :empty rule found: is the check still needed?');
console.log('[+] test_webui_row_fields: rows hide empty elements, not input fields');
