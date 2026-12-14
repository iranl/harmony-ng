// Exercise the same production transform without npm or a running Hub.
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { packLocales } from '../build/pack_locales.mjs';

const repo = fileURLToPath(new URL('../', import.meta.url));
const scratch = mkdtempSync(join(tmpdir(), 'harmony-locales-'));

async function check(project, root, names) {
  const out = join(scratch, project);
  mkdirSync(out);
  writeFileSync(join(out, 'package.json'), '{"type":"module"}');
  const plugin = packLocales();
  plugin.configResolved({ root });
  const source = lang => join(root, 'src', 'i18n', lang + '.js');
  const context = { addWatchFile() {}, error(message) { throw new Error(message); } };
  const transform = (lang, code) => plugin.transform.call(context, code, source(lang));
  assert.equal(plugin.apply, 'build');
  assert.equal(plugin.transform.call(context, '', join(root, 'elsewhere', 'en.js')), undefined);
  assert.throws(() => transform('fr', 'export default {"missing":"key"}'), /same keys/);
  for (const lang of names) {
    const text = readFileSync(source(lang), 'utf8');
    writeFileSync(join(out, lang + '.js'), transform(lang, text).code);
  }
  let count = 0;
  // Request Nynorsk before Bokmål to check loading order independence.
  for (const lang of [...names].reverse()) {
    const expected = (await import(pathToFileURL(source(lang)))).default;
    const result = (await import(pathToFileURL(join(out, lang + '.js')))).default;
    assert.deepEqual(result, expected, project + '/' + lang);
    count += Object.keys(expected).length;
  }
  console.log('ok', project, names.length, 'languages and', count, 'translated entries');
}

try {
  for (const name of ['android-app', 'frontend']) {
    const root = join(repo, name);
    const languages = readdirSync(join(root, 'src', 'i18n'))
      .filter(f => /^[a-z]{2}\.js$/.test(f)).map(f => f.slice(0, 2)).sort();
    assert.ok(languages.includes('en') && languages.includes('nb') && languages.includes('nn'));
    await check(name, root, languages);
  }
  const root = join(scratch, 'fictional');
  mkdirSync(join(root, 'src', 'i18n'), { recursive: true });
  writeFileSync(join(root, 'package.json'), '{"type":"module"}');
  for (const [lang, strings] of Object.entries({
    en: { a: 'same', b: 'English', c: '1\t2', d: 'end' },
    nb: { d: 'last', b: '', a: 'same', c: 'first' },
    nn: { a: 'other', b: '', c: '1\t2', d: 'last' },
    fr: { b: 'English', a: 'same', d: 'end', c: 'été {name}\n$&' },
  })) {
    writeFileSync(join(root, 'src', 'i18n', lang + '.js'),
      'export default ' + JSON.stringify(strings) + ';');
  }
  await check('reordered', root, ['en', 'fr', 'nb', 'nn']);
} finally {
  rmSync(scratch, { recursive: true, force: true });
}
