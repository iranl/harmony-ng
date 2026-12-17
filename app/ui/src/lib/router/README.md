# router/

The hash router, route definitions and redirects shared by the four destinations. Views are
loaded on demand so the Remote tab is usable before the rest of the code arrives.

| File               | Role                                                                                |
| ------------------ | ----------------------------------------------------------------------------------- |
| `match.ts`         | Pure path normalization, pattern matching and `:param` filling.                     |
| `routes.ts`        | Route table (patterns, tab, title key, parent, admin only, lazy loader), redirects. |
| `router.svelte.ts` | Reactive router: URL is the source of truth, history-aware back, lazy loading.      |

Routes live in the URL (`#/devices/tv-1/commands`), so a deep route survives a reload and the
browser Back button works. The in-app back button returns to the previous page when there is
one, and falls back to the route's parent for a deep link opened in a fresh tab.

A route marked `adminOnly` is a page whose calls the Hub refuses to the `user` role (docs/API.md
11.5): the shell shows "Admin only" in its place to that role, also when it comes by the
address, and `isAdminOnly(path)` lets a list leave such pages out. A page open to every role
under a section of admin pages gets a route of its own before the section's (`/settings/users`,
`/settings/app`).

Old addresses redirect from the table in `routes.ts`; add an entry there with the reason
instead of keeping a stale view alive. The component gallery at `#/dev/gallery` is only part of
development and test builds.

## Screens

The shell renders the route's screen with its `:params` as a prop, and puts the router in
context:

```svelte
<script lang="ts">
  import { getRouter, type ScreenProps } from '../../lib/router/router.svelte';

  let { params }: ScreenProps = $props(); // { id: 'tv-1' } at #/devices/tv-1
  const router = getRouter(); // router.navigate('/devices/tv-1/commands'), router.back()
</script>
```

A test mounts a screen on its own with the same context:
`render(Screen, { props, context: routerContext(router) })`, `routerContext()` coming from
`context.ts`.

A sub-page fills the shell's top bar with its own title and actions (a device's name and its
power) through `useTopBar()` from `features/shell/top-bar.svelte.ts`, called while
the screen initialises; the route's `titleKey` shows until then and after the screen leaves.
Two routes may load one screen, as a device's Remote and Commands tabs do: given the same
loader, they share one cached component, so the shell keeps the screen mounted between them; it
reads `router.route.name` to tell which tab is open. Such a tab change navigates with
`{ replace: true, keepFocus: true }`: Back still leaves the screen, and the shell leaves the focus
and the scroll where they are instead of moving them to the heading.

## Unsaved changes

A screen with a form declares when it has unsaved changes; leaving it then asks "Discard
changes?" (docs/UI_DESIGN.md 10.2), and the guard goes away with the screen:

```svelte
<script lang="ts">
  import { guardUnsavedChanges } from '../../lib/router/router.svelte';

  let name = $state(saved.name);
  guardUnsavedChanges(() => name !== saved.name);
</script>
```

Every way out asks, and the shell shows the dialog, with "Keep editing" focused:

- `navigate()` and the top bar Back (`back()`) ask before they move;
- a link (bottom bar, navigation rail, a list row) or the browser's Back and Forward have already
  changed the address: the router puts it back (`history.go()` for a history step,
  `history.back()` over the link's new entry) and asks. "Keep editing" leaves the URL and the
  history as they were; "Discard" repeats the move (the same history step, or the link as a new
  entry);
- a reload or a closed tab gets the browser's own prompt (`beforeunload`).

A screen whose changes go to the remotes (an activity, a device, a remote's settings or button
map) passes `{ holdsPush: true }`: the RF banner holds Push back while they are unsaved
(`router.pushHeld`), since a push would leave them out. Other screens (the Hub, the network)
keep Push offered. A save in flight should still count as unsaved.

A screen that saves in place passes `{ saving }` too, true while its save waits for the Hub. A way
out taken meanwhile, the top bar Back included, is held: the address is put back and no dialog
opens. When the save ends (`saving()` turns false), the way out goes on if the changes are stored,
or asks "Discard changes?" if they are still unsaved (the save failed, or the form changed while
it ran). A held way out waits for every save of the page; it goes at once if the screen goes
during its save, and another move that goes through drops it. A reload or a closed tab still asks.

A language change only redraws the texts, so the unsaved values stay
(docs/UI_INVENTORY.md 19.06). A screen whose data the Hub can change meanwhile uses
`followConfigChanges()` from `../services/config-changes.svelte.ts` so a live refresh does not
overwrite the input (19.04).

A legacy address that already names a route (`#activities`) is rewritten to its canonical form
(`#/activities`) in place, without a new history entry.

Routes match the path only, and no screen reads a query string yet. The canonical rewrite keeps
one (`#/devices/tv-1/?tab=x` becomes `#/devices/tv-1?tab=x`), but a redirect, the root (`#/`)
and `navigate()` drop it: they go to a path. The screen that first needs a query adds it to
these paths.
