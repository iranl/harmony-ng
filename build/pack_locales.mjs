// Ship the keys once. Keep normal, human-readable dictionaries for translators,
// development and the key/placeholder checker. The Hub only serves static files.
// The language files must stay JSON after `export default` (double quotes, no
// comments): the build reads them with JSON.parse.
import { readFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

function dictionary(code) {
  return JSON.parse(code.trim().replace(/^export default\s+/, '').replace(/;$/, ''));
}

// A blank slot means "same as the base". Use ordinary arrays when that
// encoding would lose a real empty string or a tab in a translation.
function pack(items) {
  if (items.some(v => v === '' || v?.includes('\t'))) return JSON.stringify(items);
  return JSON.stringify(items.join('\t')) + ".split('\\t').map(v => v || null)";
}

export function packLocales() {
  let folder;
  return {
    name: 'harmony:pack-locales',
    apply: 'build',
    enforce: 'pre',
    configResolved(config) {
      folder = resolve(config.root, 'src/i18n');
    },
    transform(code, id) {
      if (resolve(dirname(id)) !== folder || !/^[a-z]{2}\.js$/.test(basename(id))) return;
      const lang = basename(id, '.js');
      const read = name => {
        const file = join(folder, name + '.js');
        this.addWatchFile(file);
        return dictionary(readFileSync(file, 'utf8'));
      };
      const current = dictionary(code);
      const en = lang === 'en' ? current : read('en');
      const keys = Object.keys(en);
      const bad = keys.filter(k => typeof en[k] !== 'string');
      if (bad.length) this.error(`en.js: not a string: ${bad.join(', ')}`);
      // As t() at run time, a missing or empty text reads as English (undefined
      // here) and a key English lacks is left out. A non-string text is replaced
      // by English too, where t() would show the value itself.
      const values = (name, data) => {
        const extra = Object.keys(data).filter(k => !Object.hasOwn(en, k));
        const odd = keys.filter(k => Object.hasOwn(data, k) && typeof data[k] !== 'string');
        if (extra.length) this.warn(`${name}.js: left out, English has no such key: ${extra.join(', ')}`);
        if (odd.length) this.warn(`${name}.js: not a string, English is used: ${odd.join(', ')}`);
        return keys.map(k => typeof data[k] === 'string' && data[k] !== '' ? data[k] : undefined);
      };
      // nn.js re-exports its half of nb.js's list, where its texts are read (and
      // warned about once).
      if (lang === 'nn') {
        return { code: "import { nynorsk } from './nb.js'; export default nynorsk();", map: null };
      }
      const labels = lang === 'en' ? keys.map(k => en[k]) : values(lang, current);
      if (lang === 'en') {
        return {
          code: `const keys = ${pack(keys)};
            const base = ${pack(labels)};
            export default Object.fromEntries(keys.map((k, i) => [k, base[i]]));
            export function unpack(v, stride = 1, offset = 0) {
              return Object.fromEntries(keys.map((k, i) =>
                [k, v[i * stride + offset] ?? v[i * stride] ?? base[i]]));
            }`,
          map: null,
        };
      }

      // Bokmål and Nynorsk share one interleaved list, so gzip finds their
      // common phrases in the same window.
      const nb = lang === 'nb';
      const nn = nb ? values('nn', read('nn')) : null;
      const changed = labels.map((v, i) => v === undefined || v === en[keys[i]] ? null : v);
      // A blank Nynorsk slot reads as Bokmål, so a Nynorsk text that is missing
      // stores the English one (blank again when Bokmål has the English text).
      const nnSlot = i => {
        const v = nn[i] ?? en[keys[i]];
        return v === (changed[i] ?? en[keys[i]]) ? null : v;
      };
      const data = nb ? changed.flatMap((v, i) => [v, nnSlot(i)]) : changed;
      return {
        code: `import { unpack } from './en.js';
          const data = ${pack(data)};
          export default unpack(data, ${nb ? 2 : 1});
          ${nb ? 'export function nynorsk() { return unpack(data, 2, 1); }' : ''}`,
        map: null,
      };
    },
  };
}
