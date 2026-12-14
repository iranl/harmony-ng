// Ship the keys once. Keep normal, human-readable dictionaries for translators,
// development and the key/placeholder checker. The Hub only serves static files.
import { readFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

function dictionary(code) {
  // Both projects use a default JSON object, sometimes with a trailing comma.
  const text = code.trim().replace(/^export default\s+/, '').replace(/;$/, '');
  return JSON.parse(text.replace(/,\s*}$/, '}'));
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
      const values = data => {
        if (keys.length !== Object.keys(data).length ||
            keys.some(k => !Object.hasOwn(data, k) || typeof data[k] !== 'string')) {
          this.error('Each language must have the same keys as English and only string values');
        }
        return keys.map(k => data[k]);
      };
      const labels = values(current);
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

      // Interleave the two Norwegian variants so gzip sees common phrases in
      // the same window. Only requesting a Norwegian variant needs this chunk.
      if (lang === 'nn') {
        return { code: "import { nynorsk } from './nb.js'; export default nynorsk();", map: null };
      }
      const nb = lang === 'nb';
      const nn = nb ? values(read('nn')) : null;
      const changed = labels.map((v, i) => v === en[keys[i]] ? null : v);
      const data = nb ? changed.flatMap((v, i) => [v, nn[i] === labels[i] ? null : nn[i]]) : changed;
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
