# components/

Reusable presentation components: buttons, fields, switches, lists, cards, bars, sheets,
dialogs, menus, snackbars, banners, progress and empty states. A component that only one
feature uses belongs in that feature instead.

`snackbar.svelte.ts` holds the snackbar queue. `appSnackbar()` returns the app's queue, created on
first call; the app shell mounts its one host above the bottom bar, or beside the rail on
expanded windows. A screen calls `appSnackbar().show(message)` for information (4 s) and
`show(message, { action })` for an error with a way out such as Retry (8 s). A bar that sticks to
the bottom of a page keeps the snackbar above it with `{@attach keepSnackbarAbove()}`, as
`SaveBar` does: a new bar of its own needs it too, and `bottom: var(--shell-bottom-inset, 0px)` to
stay above the bottom bar.
