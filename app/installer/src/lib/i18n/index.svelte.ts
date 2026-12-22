/**
 * The installer's texts, in the language the web app's i18n shows (`getLocale()`, reactive).
 *
 * The web app's catalogues hold its own texts and go into the Hub's build, so the installer keeps
 * its texts here, in the same format and checked by the same script (`npm run i18n:check`). Its
 * texts have no plural forms: `{name}` placeholders only. The texts of install_hub.py are under
 * `script`, by the script's message keys (`script.<group>.<name>`).
 */
import { getLocale, type Locale } from '@ui/lib/i18n/index.svelte';
import de from './locales/de';
import en, { type InstallerCatalog, type InstallerKey } from './locales/en';
import es from './locales/es';
import fr from './locales/fr';
import he from './locales/he';
import it from './locales/it';
import nb from './locales/nb';
import nl from './locales/nl';
import nn from './locales/nn';

export type { InstallerKey } from './locales/en';

// A desktop app: all nine are small enough to bundle.
const catalogs: Record<Locale, InstallerCatalog> = { en, de, es, fr, it, nl, nb, nn, he };

/** The text at a dotted path of the current language's catalogue, or undefined. */
export function lookup(path: string): string | undefined {
  let node: unknown = catalogs[getLocale()];
  for (const part of path.split('.')) {
    node = typeof node === 'object' && node !== null ? Reflect.get(node, part) : undefined;
  }
  return typeof node === 'string' ? node : undefined;
}

/** The installer's text for `key` in the current language, with `{name}` placeholders filled. */
export function ti(
  key: InstallerKey,
  params: Readonly<Record<string, string | number>> = {},
): string {
  return (lookup(key) ?? key).replace(/\{(\w+)\}/g, (match, name: string) =>
    name in params ? String(params[name]) : match,
  );
}
