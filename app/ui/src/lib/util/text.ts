/** The UTF-8 size of a text: the Hub limits its fields in bytes, not in characters. */
export function byteLength(text: string): number {
  return new TextEncoder().encode(text).length;
}
