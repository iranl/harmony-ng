import { readFile } from 'node:fs/promises';
import { basename, dirname, join } from 'node:path';
import { transformWithOxc, type Plugin } from 'vite';
import type { Catalog } from '../src/lib/i18n/locales/en.ts';
import { keysOf, packMessages } from '../src/lib/i18n/catalog-pack.ts';

/** A catalogue module, `src/lib/i18n/locales/<code>.ts`. */
const CATALOG = /[\\/]src[\\/]lib[\\/]i18n[\\/]locales[\\/][a-z]{2}\.ts$/;
/** The keys they share, `src/lib/i18n/catalog-keys.ts`. */
const KEYS = /[\\/]src[\\/]lib[\\/]i18n[\\/]catalog-keys\.ts$/;

/** The default export of a module's JavaScript, which imports nothing but types. */
async function evaluate(code: string): Promise<Catalog> {
  const url = `data:text/javascript;base64,${Buffer.from(code, 'utf8').toString('base64')}`;
  return ((await import(url)) as { default: Catalog }).default;
}

/**
 * Ships each catalogue as its messages along English's keys, and those keys once, in
 * `catalog-keys.ts` (src/lib/i18n/catalog-pack.ts): a catalogue module still exports the
 * catalogue, rebuilt when it loads, without importing English. A key English does not have stops
 * the build; a key the translation lacks gets English's message, with a warning. Runs once
 * TypeScript is stripped, on the module's own code.
 */
export function packCatalogs(): Plugin {
  /** English as last read: the file is read on each transform, evaluated when it changed. */
  let english: { source: string; catalog: Promise<Catalog> } | undefined;

  async function loadEnglish(file: string): Promise<Catalog> {
    const source = await readFile(file, 'utf8');
    if (english?.source !== source) {
      const catalog = transformWithOxc(source, file, { lang: 'ts' }).then(({ code }) =>
        evaluate(code),
      );
      english = { source, catalog };
    }
    return english.catalog;
  }

  return {
    name: 'harmony-ng:pack-catalogs',
    enforce: 'post',
    async transform(code, id) {
      if (KEYS.test(id)) {
        const englishFile = join(dirname(id), 'locales', 'en.ts');
        this.addWatchFile(englishFile);
        const keys = keysOf(await loadEnglish(englishFile));
        return { code: `export default ${JSON.stringify(keys)};`, map: null };
      }
      if (!CATALOG.test(id)) return null;
      const file = basename(id);
      const englishFile = join(dirname(id), 'en.ts');
      this.addWatchFile(englishFile);
      const { messages, missing, extra } = packMessages(
        await loadEnglish(englishFile),
        await evaluate(code),
      );
      if (extra.length > 0) {
        this.error(`${file}: keys English does not have, or not as a message: ${extra.join(', ')}`);
      }
      if (missing.length > 0)
        this.warn(`${file}: missing, shown in English: ${missing.join(', ')}`);
      return {
        code: [
          "import keys from '../catalog-keys';",
          "import { unpackMessages } from '../catalog-pack';",
          `export default unpackMessages(keys, ${JSON.stringify(messages)});`,
        ].join('\n'),
        map: null,
      };
    },
  };
}
