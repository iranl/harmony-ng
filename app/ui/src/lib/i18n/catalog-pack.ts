/**
 * The translations ship without their keys: English has them all. At build time,
 * `packCatalogs()` (scripts/pack-catalogs.ts) replaces a translation's object with one slot per
 * English message, in English's key order (`packMessages`): the translation's message, or `null`
 * where it has none. Its chunk rebuilds the catalogue along English's keys when it loads
 * (`unpackMessages`) and leaves a `null` slot out, so `t()` falls back to English for that key,
 * as it does for a key missing from a catalogue.
 *
 * The build also loads this module, from vite.config.ts: it imports nothing but types.
 */
import type { Catalog, Message, PluralMessage } from './locales/en';

/** A group of a catalogue: messages and nested groups. */
interface Group {
  readonly [key: string]: Message | Group;
}

/** A translation's messages along English's keys; `null` where it has none. */
export type PackedMessages = (Message | null)[];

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
  readonly messages: PackedMessages;
  /** Keys English has and the translation lacks: shown in English. */
  readonly missing: string[];
  /** Keys the translation has and English does not, or with a message where English has a group. */
  readonly extra: string[];
}

/** A translation's messages along English's keys (see the module comment). */
export function packMessages(english: Catalog, translation: Catalog): Packed {
  const messages: PackedMessages = [];
  const missing: string[] = [];
  const extra: string[] = [];
  const walk = (reference: Group, group: Group | undefined, prefix: string): void => {
    for (const [key, value] of Object.entries(reference)) {
      const path = prefix + key;
      const own = group && Object.hasOwn(group, key) ? group[key] : undefined;
      if (isMessage(value)) {
        if (isMessage(own)) messages.push(own);
        else {
          messages.push(null);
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

/** The catalogue with English's keys and the translation's messages; see `packMessages`. */
export function unpackMessages(english: Catalog, messages: Readonly<PackedMessages>): Catalog {
  let next = 0;
  const build = (reference: Group): Group => {
    const group: Record<string, Message | Group> = {};
    for (const [key, value] of Object.entries(reference)) {
      if (isMessage(value)) {
        const message = messages[next++];
        if (message !== null && message !== undefined) group[key] = message;
      } else {
        group[key] = build(value);
      }
    }
    return group;
  };
  const catalog = build(english);
  if (next !== messages.length) {
    throw new Error(`The translation has ${messages.length} slots, English ${next} messages.`);
  }
  // English's keys, less those the translation lacks: what t() reads, falling back to English.
  return catalog as Catalog;
}
