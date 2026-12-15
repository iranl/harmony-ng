// The legacy UI's packed translations (build/pack_locales.mjs): every language reads the same
// text through the packed form as through its source file, and the build falls back to English as
// t() does at run time (and also for a non-string text, which t() would show). With android-app's dependencies installed (npm ci), one real build: the shipped
// web-languages chunk holds every source dictionary. No Hub and no network.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { packLocales } from '../build/pack_locales.mjs';

const repo = fileURLToPath(new URL('../', import.meta.url));
const app = join(repo, 'android-app');
const scratch = mkdtempSync(join(tmpdir(), 'harmony-locales-'));

// What t() shows for each English key: the language's text, else English (android-app/src/i18n.js)
function shown(dict, en) {
  return Object.fromEntries(Object.keys(en).map(k =>
    [k, typeof dict[k] === 'string' && dict[k] !== '' ? dict[k] : en[k]]));
}

function plugin(root) {
  const p = packLocales();
  p.configResolved({ root });
  const warnings = [];
  const context = {
    addWatchFile() {},
    warn(message) { warnings.push(message); },
    error(message) { throw new Error(message); },
  };
  const source = name => join(root, 'src', 'i18n', name);
  const transform = (name, code = readFileSync(source(name), 'utf8')) => p.transform.call(context, code, source(name));
  return { p, context, source, transform, warnings };
}

// Packs each language of ROOT into its own folder, imports it (Nynorsk before Bokmål, so the
// order does not matter) and compares it with the source. Returns the packed size in bytes.
async function check(project, root, names) {
  const out = join(scratch, project);
  mkdirSync(out);
  writeFileSync(join(out, 'package.json'), '{"type":"module"}');
  const { source, transform, warnings } = plugin(root);
  let size = 0;
  for (const lang of names) {
    const code = transform(lang + '.js').code;
    size += code.length;
    writeFileSync(join(out, lang + '.js'), code);
  }
  const en = (await import(pathToFileURL(source('en.js')))).default;
  let count = 0;
  for (const lang of [...names].reverse()) {
    const expected = (await import(pathToFileURL(source(lang + '.js')))).default;
    const result = (await import(pathToFileURL(join(out, lang + '.js')))).default;
    assert.deepEqual(result, lang === 'en' ? expected : shown(expected, en), project + '/' + lang);
    count += Object.keys(result).length;
  }
  console.log('ok', project, names.length, 'languages and', count, 'translated entries');
  return { size, warnings };
}

function fictional(name, languages) {
  const root = join(scratch, name);
  mkdirSync(join(root, 'src', 'i18n'), { recursive: true });
  writeFileSync(join(root, 'package.json'), '{"type":"module"}');
  for (const [file, strings] of Object.entries(languages)) {
    const text = typeof strings === 'string' ? strings : 'export default ' + JSON.stringify(strings) + ';';
    writeFileSync(join(root, 'src', 'i18n', file), text);
  }
  return root;
}

try {
  // the real files, and the saving: the packed list is smaller than the plain dictionaries
  const languages = readdirSync(join(app, 'src', 'i18n'))
    .filter(f => /^[a-z]{2}\.js$/.test(f)).map(f => f.slice(0, 2)).sort();
  assert.ok(languages.includes('en') && languages.includes('nb') && languages.includes('nn'));
  const real = await check('android-app', app, languages);
  const plain = languages.reduce((n, l) => n + readFileSync(join(app, 'src', 'i18n', l + '.js'), 'utf8').length, 0);
  assert.ok(real.size < plain * 0.9, `packed ${real.size} B is not smaller than the sources ${plain} B`);
  assert.deepEqual(real.warnings, []);
  console.log('ok packed', real.size, 'B of', plain, 'B');

  // keys in another order, tabs and replacement patterns in texts
  await check('reordered', fictional('reordered-src', {
    'en.js': { a: 'same', b: 'English', c: '1\t2', d: 'end' },
    'nb.js': { d: 'last', b: 'bokmål', a: 'same', c: 'first' },
    'nn.js': { a: 'other', b: 'bokmål', c: '1\t2', d: 'last' },
    'fr.js': { b: 'English', a: 'same', d: 'end', c: 'été {name}\n$&' },
  }), ['en', 'fr', 'nb', 'nn']);

  // a real empty English text with no tab in the list stays empty (and is not "same as English")
  await check('empty', fictional('empty-src', {
    'en.js': { a: '', b: 'English' },
    'nb.js': { a: 'x', b: 'y' },
    'nn.js': { a: 'x', b: 'z' },
  }), ['en', 'nb', 'nn']);

  // missing, empty and non-string texts read as English (in Nynorsk too, not as Bokmål), keys
  // English lacks are left out, and each is named in a warning, once
  const tolerant = await check('tolerant', fictional('tolerant-src', {
    'en.js': { a: 'one', b: 'two', c: 'three' },
    'fr.js': { a: 'un', b: 2, old: 'ancien' },
    'nb.js': { a: 'en', b: 'to', c: 'tre' },
    'nn.js': { a: '', c: 'tri', gammal: 'gammalt' },
  }), ['en', 'fr', 'nb', 'nn']);
  assert.deepEqual(tolerant.warnings.sort(), [
    'fr.js: left out, English has no such key: old',
    'fr.js: not a string, English is used: b',
    'nn.js: left out, English has no such key: gammal',
  ]);

  // what the plugin leaves alone, and what it refuses
  const { p, context, transform } = plugin(fictional('other-src', {
    'en.js': { a: 'one' },
    'helpers.js': 'export const x = 1;',
  }));
  assert.equal(p.apply, 'build');
  assert.equal(transform('helpers.js'), undefined, 'only two-letter language files are packed');
  assert.equal(p.transform.call(context, 'export default {"a":"one"}', join(scratch, 'elsewhere', 'en.js')), undefined);
  assert.throws(() => transform('en.js', 'export default {"a": 1}'), /en\.js: not a string: a/);

  // the two rules the saving comes from: a text equal to English is stored blank, and a list
  // without empty texts or tabs is one tab-joined string
  const enc = plugin(fictional('encoding-src', {
    'en.js': { a: 'kept once', b: 'English' },
    'fr.js': { a: 'kept once', b: 'Anglais' },
  }));
  const fr = enc.transform('fr.js').code;
  assert.ok(!fr.includes('kept once'), 'a text equal to English is not stored again');
  assert.ok(fr.includes(`.split('\\t')`), fr);
  console.log('ok other files are left alone, a non-string English text is refused');

  // one real build: the chunk the Hub serves holds every source dictionary
  const vite = join(app, 'node_modules', 'vite', 'bin', 'vite.js');
  if (!existsSync(vite)) {
    console.log('skip build: android-app has no node_modules (npm ci in android-app)');
  } else {
    const dist = join(scratch, 'dist');
    const run = spawnSync(process.execPath, [vite, 'build', '--outDir', dist, '--emptyOutDir', '--logLevel', 'warn'],
      { cwd: app, encoding: 'utf8' });
    assert.equal(run.status, 0, run.stdout + run.stderr);
    const assets = readdirSync(join(dist, 'assets'));
    const chunks = assets.filter(f => /^web-languages-[\w-]+\.js$/.test(f));
    assert.equal(chunks.length, 1, assets.join(' '));
    assert.ok(!assets.some(f => /^languages-/.test(f)), 'an update removes web-* chunks, not languages-*');
    const page = readFileSync(join(dist, 'index.html'), 'utf8');
    const main = assets.filter(f => /^index-[\w-]+\.js$/.test(f)).map(f => readFileSync(join(dist, 'assets', f), 'utf8'));
    assert.ok([page, ...main].some(text => text.includes(chunks[0])), 'the page or its bundle names the chunk');
    // packed, not the plain dictionaries: an English key is in the chunk once, not once a language
    const chunk = readFileSync(join(dist, 'assets', chunks[0]), 'utf8');
    assert.equal(chunk.split('screen_button_lbl').length - 1, 1, 'each key is shipped once');
    const built = Object.values(await import(pathToFileURL(join(dist, 'assets', chunks[0])).href))
      // Static imports expose the dictionary directly. A dynamic import
      // exposes its module namespace, with the same dictionary under default.
      .map(v => v?.[Symbol.toStringTag] === 'Module' ? v.default : v)
      .filter(v => v && typeof v === 'object' && !Array.isArray(v));
    const en = (await import(pathToFileURL(join(app, 'src', 'i18n', 'en.js')))).default;
    for (const lang of languages) {
      const expected = (await import(pathToFileURL(join(app, 'src', 'i18n', lang + '.js')))).default;
      const want = lang === 'en' ? expected : shown(expected, en);
      assert.ok(built.some(d => { try { assert.deepEqual(d, want); return true; } catch { return false; } }), lang);
    }
    console.log('ok build:', chunks[0], 'holds all', languages.length, 'dictionaries');
  }
  console.log('all passed');
} finally {
  rmSync(scratch, { recursive: true, force: true });
}
