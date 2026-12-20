/**
 * The keys of a remote's map that turn a key layer on, by the Hub's rules for a `layer_toggle`
 * (docs/API.md 6.7 for the Bluetooth remote, 7.6 for an RF slot, which keep their activities
 * alike): one that names a layer turns that layer on, in any activity it is bound in; one that
 * names none turns on the activity's own layer.
 */

/** A map's activities: each activity's keys by activity id, `-1` for the keys of every activity. */
type Activities = Readonly<Record<string, unknown>> | undefined;

/** A key that turns the layer on, and the activities whose keys bind it so. */
export interface LayerSource {
  key: string;
  activities: string[];
}

const FALLBACK = '-1';

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

/** The layer each `layer_toggle` of a binding turns on (its press, long or double press): '' for none named. */
function toggledLayers(binding: unknown): string[] {
  if (!isRecord(binding)) return [];
  return [binding, binding['longPress'], binding['doublePress']]
    .filter((each): each is Record<string, unknown> => isRecord(each))
    .filter((each) => each['action'] === 'layer_toggle')
    .map((each) => (typeof each['layer'] === 'string' ? each['layer'] : ''));
}

/**
 * The keys that turn on the named layer `name`, or with `name` '' the own layer of `activity`: a
 * toggle naming no layer in that activity's keys, or in the keys of every activity (`-1`) where
 * the activity leaves the key out.
 */
export function layerSources(
  activities: Activities,
  name: string,
  activity: string,
): LayerSource[] {
  const found = new Map<string, string[]>();
  const add = (key: string, id: string) => found.set(key, [...(found.get(key) ?? []), id]);
  const keysOf = (id: string) => {
    const keys = activities?.[id];
    return isRecord(keys) ? keys : {};
  };
  if (name) {
    for (const id of Object.keys(activities ?? {})) {
      for (const [key, binding] of Object.entries(keysOf(id))) {
        if (toggledLayers(binding).includes(name)) add(key, id);
      }
    }
  } else {
    const own = keysOf(activity);
    for (const [key, binding] of Object.entries(own)) {
      if (toggledLayers(binding).includes('')) add(key, activity);
    }
    for (const [key, binding] of Object.entries(keysOf(FALLBACK))) {
      if (!(key in own) && toggledLayers(binding).includes('')) add(key, FALLBACK);
    }
  }
  return [...found].map(([key, ids]) => ({ key, activities: ids }));
}
