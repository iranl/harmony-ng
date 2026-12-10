/**
 * Pseudo-localisation, for tests only.
 *
 * `pseudoLocalize` accents ASCII letters, pads the text with dots so it is 30% longer than the
 * English one, and wraps it in brackets. `pseudoCatalog` applies it to the whole English
 * catalogue. Render screens with it to catch hard-coded strings and clipped labels.
 *
 * Nothing in the app imports this module, so it is not part of the build.
 */
import en, { type Catalog } from './locales/en';

const ACCENTS: Readonly<Record<string, string>> = {
  a: 'á',
  b: 'ƀ',
  c: 'ç',
  d: 'ð',
  e: 'é',
  f: 'ƒ',
  g: 'ĝ',
  h: 'ĥ',
  i: 'í',
  j: 'ĵ',
  k: 'ķ',
  l: 'ļ',
  m: 'ɱ',
  n: 'ñ',
  o: 'ó',
  p: 'þ',
  q: 'ǫ',
  r: 'ŕ',
  s: 'š',
  t: 'ţ',
  u: 'ú',
  v: 'ṽ',
  w: 'ŵ',
  x: 'ẋ',
  y: 'ý',
  z: 'ž',
  A: 'Á',
  B: 'Ɓ',
  C: 'Ç',
  D: 'Ð',
  E: 'É',
  F: 'Ƒ',
  G: 'Ĝ',
  H: 'Ĥ',
  I: 'Í',
  J: 'Ĵ',
  K: 'Ķ',
  L: 'Ļ',
  M: 'Ṁ',
  N: 'Ñ',
  O: 'Ó',
  P: 'Þ',
  Q: 'Ǫ',
  R: 'Ŕ',
  S: 'Š',
  T: 'Ţ',
  U: 'Ú',
  V: 'Ṽ',
  W: 'Ŵ',
  X: 'Ẋ',
  Y: 'Ý',
  Z: 'Ž',
};

/** Padding character; it is not a letter, so it cannot be mistaken for a translation. */
const PADDING = '·';

/**
 * Pseudo-localise one message. `{placeholders}` are kept byte for byte so interpolation and the
 * checker keep working; only the surrounding text is accented and padded.
 */
export function pseudoLocalize(text: string): string {
  const body = text
    .split(/(\{[a-zA-Z0-9_]+\})/)
    .map((part) =>
      part.startsWith('{')
        ? part
        : [...part].map((character) => ACCENTS[character] ?? character).join(''),
    )
    .join('');
  // 30% longer is the rule for sentences, but short labels grow far more in translation
  // ("Retry" is 3.2 times longer in Dutch): short texts are padded up to three times.
  const targetLength = Math.max(
    text.length + Math.ceil(text.length * 0.3),
    Math.min(text.length * 3, 20),
  );
  const padding = Math.max(0, targetLength - body.length);
  return `[${body}${PADDING.repeat(padding)}]`;
}

function pseudoNode(value: unknown): unknown {
  if (typeof value === 'string') return pseudoLocalize(value);
  if (typeof value === 'object' && value !== null) {
    return Object.fromEntries(
      Object.entries(value).map(([key, child]) => [key, pseudoNode(child)]),
    );
  }
  return value;
}

/** The whole English catalogue, pseudo-localised. */
export const pseudoCatalog: Catalog = pseudoNode(en) as Catalog;
