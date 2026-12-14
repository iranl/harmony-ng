import type { Router } from './router.svelte';

/** The key under which the app shell gives its router to the screens (`setRouterContext`). */
export const ROUTER_CONTEXT = Symbol('router');

/** The context the shell gives its screens, to mount a screen on its own in a test. */
export function routerContext(router: Router): Map<symbol, Router> {
  return new Map([[ROUTER_CONTEXT, router]]);
}
