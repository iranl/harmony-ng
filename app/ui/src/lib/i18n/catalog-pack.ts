/**
 * The catalogues ship without their keys. At build time, `packCatalogs()`
 * (scripts/pack-catalogs.ts) replaces each catalogue's object, English's included, with its
 * messages in English's key order (`packMessages`), and `catalog-keys.ts` with those keys
 * (`keysOf`). A language's chunk rebuilds its catalogue from the two when it loads
 * (`unpackMessages`), so a visit loads the texts of one language only. A key a translation lacks
 * gets English's message at build time.
 *
 * The build also loads this module, from vite.config.ts: it imports nothing but types.
 */
import type { Catalog, Message, PluralMessage } from './locales/en';

/** A group of a catalogue: messages and nested groups. */
interface Group {
  readonly [key: string]: Message | Group;
}

/** English's groups and keys, in order, with 0 in place of each message. */
export interface CatalogKeys {
  readonly [key: string]: 0 | CatalogKeys;
}

export function isPluralMessage(value: unknown): value is PluralMessage {
  return (
    typeof value === 'object' &&
    value !== null &&
    typeof (value as { other?: unknown }).other === 'string'
  );
}

function isMessage(value: unknown): value is Message {
  return typeof value === 'string' || isPluralMessage(value);
}

function isGroup(value: unknown): value is Group {
  return typeof value === 'object' && value !== null && !isPluralMessage(value);
}

/** What `packMessages` found: the messages, and the dotted keys English does not match. */
export interface Packed {
  /** One message per English key, in English's order. */
  readonly messages: Message[];
  /** Keys English has and the translation lacks: they get English's message. */
  readonly missing: string[];
  /** Keys the translation has and English does not, or with a message where English has a group. */
  readonly extra: string[];
}

/** The keys of English, for {@link unpackMessages}. */
export function keysOf(english: Catalog): CatalogKeys {
  const strip = (group: Group): CatalogKeys =>
    Object.fromEntries(
      Object.entries(group).map(([key, value]) => [key, isMessage(value) ? 0 : strip(value)]),
    );
  return strip(english);
}

/** A catalogue's messages along English's keys (see the module comment). */
export function packMessages(english: Catalog, translation: Catalog): Packed {
  const messages: Message[] = [];
  const missing: string[] = [];
  const extra: string[] = [];
  const walk = (reference: Group, group: Group | undefined, prefix: string): void => {
    for (const [key, value] of Object.entries(reference)) {
      const path = prefix + key;
      const own = group && Object.hasOwn(group, key) ? group[key] : undefined;
      if (isMessage(value)) {
        if (isMessage(own)) messages.push(own);
        else {
          messages.push(value);
          (own === undefined ? missing : extra).push(path);
        }
      } else {
        if (own !== undefined && !isGroup(own)) extra.push(path);
        walk(value, isGroup(own) ? own : undefined, `${path}.`);
      }
    }
    for (const key of Object.keys(group ?? {})) {
      if (!Object.hasOwn(reference, key)) extra.push(prefix + key);
    }
  };
  walk(english, translation, '');
  return { messages, missing, extra };
}

/** The catalogue with English's keys and the packed messages; see `packMessages`. */
export function unpackMessages(keys: CatalogKeys, messages: readonly Message[]): Catalog {
  let next = 0;
  const build = (group: CatalogKeys): Group =>
    Object.fromEntries(
      Object.entries(group).map(([key, value]) => [
        key,
        value === 0 ? messages[next++] : build(value),
      ]),
    );
  const catalog = build(keys);
  if (next !== messages.length) {
    throw new Error(`The catalogue has ${messages.length} messages, English ${next}.`);
  }
  return catalog as Catalog;
}
