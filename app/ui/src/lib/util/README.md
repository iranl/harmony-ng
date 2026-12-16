# util/

Small, framework-free helpers shared by several areas: no Svelte runes, no DOM, no Hub calls.
A helper used by one area stays in that area's folder.

| File        | Role                                                                        |
| ----------- | --------------------------------------------------------------------------- |
| `guards.ts` | Type guards for values read from the wire (`isRecord`, ...), with tests.    |
| `errors.ts` | `errorMessage()`: the text of anything thrown, for a message that shows it. |
| `text.ts`   | `byteLength()`: the UTF-8 size of a text, for the Hub's byte limits.        |
| `list.ts`   | `moveItem()`: a list with one item moved, for the editors' up and down.     |
