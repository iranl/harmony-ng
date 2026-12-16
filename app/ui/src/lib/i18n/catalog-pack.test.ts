/// <reference types="node" />
import ts from 'typescript';
import { describe, expect, it } from 'vitest';
import { packCatalogs } from '../../../scripts/pack-catalogs';
import { packMessages, unpackMessages } from './catalog-pack';
import type { Catalog } from './locales/en';

/** The translations as built (packed by the plugin, rebuilt when loaded), English excepted. */
const built = import.meta.glob<Catalog>(['./locales/*.ts', '!./locales/en.ts'], {
  import: 'default',
});
/** The same files as written. */
const sources = import.meta.glob<string>(['./locales/*.ts', '!./locales/en.ts'], {
  query: '?raw',
  import: 'default',
  eager: true,
});

/** A catalogue file evaluated as it is written, without the build. */
function evaluate(source: string): Catalog {
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2022 },
  });
  const module = { exports: {} as { default?: Catalog } };
  new Function('module', 'exports', outputText)(module, module.exports);
  if (module.exports.default === undefined) throw new Error('No default export.');
  return module.exports.default;
}

// Test catalogues: the shape and messages matter here, not the Catalog type.
const english = {
  nav: { settings: 'Settings', remote: 'Remote' },
  counts: { items: { one: '{count} item', other: '{count} items' } },
  app: { name: 'Harmony-NG' },
} as unknown as Catalog;
const french = {
  app: { name: 'Harmony-NG' },
  counts: {
    items: { one: '{count} élément', many: '{count} d’éléments', other: '{count} éléments' },
  },
  nav: { remote: 'Télécommande', settings: 'Paramètres' },
} as unknown as Catalog;

describe('catalog packing', () => {
  it('keeps every message, the plural forms of the translation and English keys', () => {
    const messages = packMessages(french);

    expect(messages).toEqual([
      'Harmony-NG',
      { one: '{count} élément', many: '{count} d’éléments', other: '{count} éléments' },
      'Télécommande',
      'Paramètres',
    ]);
    expect(unpackMessages(english, messages)).toEqual(french);
  });

  it('does not depend on the order of the keys in a file', () => {
    expect(unpackMessages(french, packMessages(english))).toEqual(english);
  });

  it('refuses a translation without the same number of messages as English', () => {
    const messages = packMessages(french);

    expect(() => unpackMessages(english, messages.slice(1))).toThrow(
      'The translation has 3 messages, English 4.',
    );
    expect(() => unpackMessages(english, [...messages, 'Extra'])).toThrow(
      'The translation has 5 messages, English 4.',
    );
  });

  it('packs the translations only', async () => {
    const plugin = packCatalogs();
    const transform = plugin.transform as (code: string, id: string) => Promise<unknown>;
    const code = 'const fr = { nav: { remote: "Télécommande" } };\nexport default fr;';

    expect(await transform(code, '/app/ui/src/lib/i18n/locales/en.ts')).toBeNull();
    expect(await transform(code, '/app/ui/src/lib/i18n/catalog-pack.ts')).toBeNull();
    expect(await transform(code, '/app/ui/src/lib/i18n/locales/fr.ts')).toEqual({
      code: [
        "import en from './en';",
        "import { unpackMessages } from '../catalog-pack';",
        'export default unpackMessages(en, ["Télécommande"]);',
      ].join('\n'),
      map: null,
    });
  });

  it.each(Object.keys(built))('loads %s with every message as written', async (path) => {
    const catalog = await built[path]();
    const groups = Object.keys(catalog);

    expect(catalog).toEqual(evaluate(sources[path]));
    // Rebuilt from English by unpackMessages, which sorts the keys; the files do not.
    expect(groups).toEqual([...groups].sort());
    expect(Object.keys(evaluate(sources[path]))).not.toEqual(groups);
  });
});
