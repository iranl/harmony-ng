// Keep in sync with screen_only_act_keys in http_api_remotes.c. The Hub
// strips these activity keys and the entire devices section for screenless targets.
const screenOnly = new Set([
  'screen_buttons', 'favorites', 'favoritesEnabled', 'favoritesIconOnly', 'numpadFirst', 'startPage',
  'SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap', 'icon'
]);

export function emptyMap(map, screenless = false) {
  if (!map || typeof map !== 'object' || Array.isArray(map)) return false;
  // Older editors persisted the empty response envelope alongside real sections.
  const envelope = Array.isArray(map.mappings) && map.mappings.length === 0;
  return Object.entries(map).every(([key, section]) => {
    if (envelope && (key === 'mappings' || (key === 'ok' && section === true))) return true;
    if (key === 'remote' || (screenless && key === 'devices')) return true;
    if (!['activities', 'devices', 'layers'].includes(key) || !section || typeof section !== 'object') return false;
    return Object.values(section).every(bindings => bindings && typeof bindings === 'object' &&
      Object.entries(bindings).every(([name, value]) =>
        (screenless && key === 'activities' && screenOnly.has(name)) ||
        (['screen_buttons', 'favorites'].includes(name) && Array.isArray(value) && !value.length)));
  });
}
