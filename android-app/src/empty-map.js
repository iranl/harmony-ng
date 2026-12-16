// A successful RF sync does not imply that the slot has a button map.
export function emptyMap(map) {
  if (!map || typeof map !== 'object' || Array.isArray(map)) return false;
  if (map.ok === true && Array.isArray(map.mappings) && !map.mappings.length)
    return Object.keys(map).every(key => key === 'ok' || key === 'mappings');
  return Object.entries(map).every(([key, section]) => {
    if (key === 'remote') return true;
    if (!['activities', 'devices', 'layers'].includes(key) || !section || typeof section !== 'object') return false;
    return Object.values(section).every(bindings => bindings && typeof bindings === 'object' &&
      Object.entries(bindings).every(([name, value]) =>
        ['screen_buttons', 'favorites'].includes(name) && Array.isArray(value) && !value.length));
  });
}
