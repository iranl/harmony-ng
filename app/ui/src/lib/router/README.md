# router/

The hash router, route definitions and redirects shared by the four destinations. Views are
loaded on demand so the Remote tab is usable before the rest of the code arrives.

| File               | Role                                                                           |
| ------------------ | ------------------------------------------------------------------------------ |
| `match.ts`         | Pure path normalization, pattern matching and `:param` filling.                |
| `routes.ts`        | Route table (patterns, tab, title key, parent, lazy loader), legacy redirects. |
| `router.svelte.ts` | Reactive router: URL is the source of truth, history-aware back, lazy loading. |

Routes live in the URL (`#/devices/tv-1/commands`), so a deep route survives a reload and the
browser Back button works. The in-app back button returns to the previous page when there is
one, and falls back to the route's parent for a deep link opened in a fresh tab.

Old addresses redirect from the table in `routes.ts`; add an entry there with the reason
instead of keeping a stale view alive. The component gallery at `#/dev/gallery` is only part of
development and test builds.
