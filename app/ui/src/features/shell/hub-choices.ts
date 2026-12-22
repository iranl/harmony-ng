import type { HubsStore } from '../../lib/services/hubs.svelte';

/** A Hub this app can talk to. */
export interface HubChoice {
  /** Null: the Hub that serves the page. */
  readonly id: string | null;
  readonly name: string;
  readonly active: boolean;
}

/**
 * The Hubs to switch between, the page's own first when a Hub serves it under `pageHub`. None when
 * there is nothing to choose: a single Hub.
 */
export function hubChoices(
  { hubs, activeId }: Pick<HubsStore, 'hubs' | 'activeId'>,
  pageHub: string | null,
): HubChoice[] {
  const choices = [
    ...(pageHub === null ? [] : [{ id: null, name: pageHub }]),
    ...hubs.map(({ id, name }) => ({ id, name })),
  ].map((choice) => ({ ...choice, active: choice.id === activeId }));
  return choices.length > 1 ? choices : [];
}
