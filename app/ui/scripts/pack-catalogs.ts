import type { Plugin } from 'vite';
import type { Catalog } from '../src/lib/i18n/locales/en.ts';
import { packMessages } from '../src/lib/i18n/catalog-pack.ts';

/** A translation module, `src/lib/i18n/locales/<code>.ts`, English excepted. */
const TRANSLATION = /[\\/]src[\\/]lib[\\/]i18n[\\/]locales[\\/](?!en\.ts$)[a-z]{2}\.ts$/;

/**
 * Ships each translation as its messages without their keys (src/lib/i18n/catalog-pack.ts): the
 * module still exports the whole catalogue, rebuilt from English's keys when it loads. Runs once
 * TypeScript is stripped, on the module's own code, which imports nothing but types.
 */
export function packCatalogs(): Plugin {
  return {
    name: 'harmony-ng:pack-catalogs',
    enforce: 'post',
    async transform(code, id) {
      if (!TRANSLATION.test(id)) return null;
      const url = `data:text/javascript;base64,${Buffer.from(code, 'utf8').toString('base64')}`;
      const { default: catalog } = (await import(url)) as { default: Catalog };
      return {
        code: [
          "import en from './en';",
          "import { unpackMessages } from '../catalog-pack';",
          `export default unpackMessages(en, ${JSON.stringify(packMessages(catalog))});`,
        ].join('\n'),
        map: null,
      };
    },
  };
}
