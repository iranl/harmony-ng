/// <reference types="node" />
import { resolve } from 'node:path';
import ts from 'typescript';
import { describe, expect, it, vi } from 'vitest';
import { packCatalogs } from '../../../scripts/pack-catalogs';
import { keysOf, packMessages, unpackMessages } from './catalog-pack';
import catalogKeys from './catalog-keys';
import en, { type Catalog } from './locales/en';

/** The catalogues as built: packed by the plugin, rebuilt when loaded. */
const built = import.meta.glob<Catalog>('./locales/*.ts', { import: 'default' });
/** The same files as written. */
const sources = import.meta.glob<string>('./locales/*.ts', {
  query: '?raw',
  import: 'default',
  eager: true,
});

/** The path of a file of this folder, as the build gives a module's id. */
const I18N_DIR = resolve(process.cwd(), 'src/lib/i18n');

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

/** French as written, with `edit` applied to its `nav` group. */
function frenchWith(edit: (nav: Record<string, unknown>) => void): Catalog {
  const french = structuredClone(evaluate(sources['./locales/fr.ts']));
  edit(french.nav as unknown as Record<string, unknown>);
  return french;
}

/** Runs the plugin on a module of `catalog` at `file` of this folder. */
async function transform(catalog: Catalog, file = './locales/fr.ts') {
  const context = {
    addWatchFile: vi.fn(),
    warn: vi.fn(),
    error: (message: string): never => {
      throw new Error(message);
    },
  };
  // The hook as the plugin defines it, a plain function, with the context it uses.
  const run = packCatalogs().transform as unknown as (
    this: typeof context,
    code: string,
    id: string,
  ) => unknown;
  const result = await run.call(
    context,
    `const catalog = ${JSON.stringify(catalog)};\nexport default catalog;`,
    resolve(I18N_DIR, file),
  );
  return { result, context };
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
  it("packs along English's keys, with the translation's own plural forms", () => {
    const { messages, missing, extra } = packMessages(english, french);

    expect(messages).toEqual([
      'Paramètres',
      'Télécommande',
      { one: '{count} élément', many: '{count} d’éléments', other: '{count} éléments' },
      'Harmony-NG',
    ]);
    expect([missing, extra]).toEqual([[], []]);
    expect(unpackMessages(keysOf(english), messages)).toEqual(french);
  });

  it("gives a key the translation lacks English's message", () => {
    const withoutRemote = { ...french, nav: { settings: 'Paramètres' } } as unknown as Catalog;
    const { messages, missing } = packMessages(english, withoutRemote);

    expect(messages).toEqual(['Paramètres', 'Remote', expect.anything(), 'Harmony-NG']);
    expect(missing).toEqual(['nav.remote']);
    expect(unpackMessages(keysOf(english), messages).nav.remote).toBe('Remote');
  });

  it('names a key English does not have, and a message where English has a group', () => {
    const odd = { ...french, nav: 'Navigation', extra: { a: 'A' } } as unknown as Catalog;

    expect(packMessages(english, odd)).toMatchObject({
      missing: ['nav.settings', 'nav.remote'],
      extra: ['nav', 'extra'],
    });
  });

  it('keeps every other French message under its key when one is missing or renamed', () => {
    const withoutActivities = frenchWith((nav) => delete nav.activities);
    const renamed = frenchWith((nav) => {
      nav.zzz_activities = nav.activities;
      delete nav.activities;
    });

    const packed = packMessages(en, withoutActivities);
    expect(packed.missing).toEqual(['nav.activities']);
    expect(unpackMessages(catalogKeys, packed.messages)).toEqual(
      frenchWith((nav) => (nav.activities = en.nav.activities)),
    );
    expect(packMessages(en, renamed)).toMatchObject({
      missing: ['nav.activities'],
      extra: ['nav.zzz_activities'],
    });
  });

  it('refuses messages that do not match the number of English keys', () => {
    const { messages } = packMessages(english, french);

    expect(() => unpackMessages(keysOf(english), messages.slice(1))).toThrow(
      'The catalogue has 3 messages, English 4.',
    );
    expect(() => unpackMessages(keysOf(english), [...messages, 'Extra'])).toThrow(
      'The catalogue has 5 messages, English 4.',
    );
  });
});

describe('packCatalogs()', () => {
  it('packs a catalogue without importing English, and watches it', async () => {
    const { result, context } = await transform(evaluate(sources['./locales/fr.ts']));

    expect((await transform(en, './catalog-pack.ts')).result).toBeNull();
    expect(result).toEqual({
      code: expect.stringMatching(
        /^import keys from '\.\.\/catalog-keys';\nimport \{ unpackMessages \} from '\.\.\/catalog-pack';\nexport default unpackMessages\(keys, \["/,
      ),
      map: null,
    });
    expect(context.addWatchFile).toHaveBeenCalledWith(resolve(I18N_DIR, './locales/en.ts'));
    expect(context.warn).not.toHaveBeenCalled();
  });

  it('replaces the shared keys with the keys alone', async () => {
    const { result, context } = await transform(en, './catalog-keys.ts');

    expect(result).toEqual({
      code: `export default ${JSON.stringify(keysOf(en))};`,
      map: null,
    });
    expect(context.addWatchFile).toHaveBeenCalledWith(resolve(I18N_DIR, './locales/en.ts'));
  });

  it('stops the build on a renamed key, naming it', async () => {
    const renamed = frenchWith((nav) => {
      nav.zzz_activities = nav.activities;
      delete nav.activities;
    });

    await expect(transform(renamed)).rejects.toThrow(
      'fr.ts: keys English does not have, or not as a message: nav.zzz_activities',
    );
  });

  it('warns about a missing key, shipped in English', async () => {
    const { result, context } = await transform(frenchWith((nav) => delete nav.activities));

    expect(context.warn).toHaveBeenCalledWith('fr.ts: missing, shown in English: nav.activities');
    expect((result as { code: string }).code).toContain(JSON.stringify(en.nav.activities));
  });

  it.each(Object.keys(built))('loads %s with every message as written', async (path) => {
    expect(await built[path]()).toEqual(evaluate(sources[path]));
  });
});
