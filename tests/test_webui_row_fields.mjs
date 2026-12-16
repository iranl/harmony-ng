// Legacy web UI: an <input> is always :empty, so a rule that hides the empty children of a row
// must leave fields out. It hid the name field of a Bluetooth macro, and no macro could be saved
// (#620). Static check of the style sheet and the page: no browser, no Hub.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const root = new URL('../android-app/', import.meta.url);
const css = readFileSync(new URL('src/css/components.css', root), 'utf8');
const html = readFileSync(new URL('index.html', root), 'utf8');

assert.match(html, /id="btSaveCommandName"/, 'the macro name field is gone from index.html');
const rules = css.replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/([^{}]+)\{([^{}]*)\}/g);
let hiding = 0;
for (const [, selectors, body] of rules) {
  if (!/display:\s*none/.test(body)) continue;
  for (const selector of selectors.split(',').filter(s => /:empty\b/.test(s))) {
    hiding++;
    assert.ok(/:not\(input\)/.test(selector) && /:not\(textarea\)/.test(selector),
      `"${selector.trim()}" hides input fields`);
  }
}
assert.ok(hiding > 0, 'no :empty rule found: is the check still needed?');
console.log('[+] test_webui_row_fields: rows hide empty elements, not input fields');
