# util/

Small, framework-free helpers shared by several areas: no Svelte runes, no DOM, no Hub calls.
A helper used by one area stays in that area's folder.

| File        | Role                                                                     |
| ----------- | ------------------------------------------------------------------------ |
| `guards.ts` | Type guards for values read from the wire (`isRecord`, ...), with tests. |
