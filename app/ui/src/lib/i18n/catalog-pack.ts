/**
 * The translations ship without their keys: English has them all, and every catalogue has the
 * same keys (a `Catalog` type error otherwise, and `npm run i18n:check`). At build time,
 * `packCatalogs()` (scripts/pack-catalogs.ts) replaces a translation's object with its messages in
 * key order (`packMessages`); its chunk rebuilds the catalogue from English's keys when it loads
 * (`unpackMessages`). The order is the keys sorted within each group, so it does not depend on
 * how a file orders them.
 *
 * The build also loads this module, from vite.config.ts: it imports nothing but types.
 */
import type { Catalog, Message, PluralMessage } from './locales/en';

/** A group of a catalogue: messages and nested groups. */
interface Group {
  readonly [key: string]: Message | Group;
}

export function isPluralMessage(value: unknown): value is PluralMessage {
  return (
    typeof value === 'object' &&
    value !== null &&
    typeof (value as { other?: unknown }).other === 'string'
  );
}

function isMessage(value: Message | Group): value is Message {
  return typeof value === 'string' || isPluralMessage(value);
}

function sortedEntries(group: Group): [string, Message | Group][] {
  return Object.keys(group)
    .sort()
    .map((key) => [key, group[key]]);
}

/** A catalogue's messages in key order. */
export function packMessages(catalog: Catalog): Message[] {
  const messages: Message[] = [];
  const walk = (group: Group): void => {
    for (const [, value] of sortedEntries(group)) {
      if (isMessage(value)) messages.push(value);
      else walk(value);
    }
  };
  walk(catalog);
  return messages;
}

/** The catalogue with English's keys and the `messages` `packMessages` gave. */
export function unpackMessages(english: Catalog, messages: readonly Message[]): Catalog {
  let next = 0;
  const build = (group: Group): Group =>
    Object.fromEntries(
      sortedEntries(group).map(([key, value]) => [
        key,
        isMessage(value) ? messages[next++] : build(value),
      ]),
    );
  const catalog = build(english);
  if (next !== messages.length) {
    throw new Error(`The translation has ${messages.length} messages, English ${next}.`);
  }
  // English's keys, each holding the translation's message: the shape of a Catalog.
  return catalog as Catalog;
}
