// The fixed value of a Home Assistant slider or select (docs/API.md 12.4 "Fixed values in
// bindings"). No editor of this UI sets one yet, but a binding or step that has one keeps it
// through an edit while it still names the same device and command; a binding to another
// command drops it (it was the old command's value).
export function keptValue(prev, deviceId, command) {
  if (!prev || prev.value === undefined || prev.value === null) return {};
  const prevDevice = prev.deviceId ?? prev.targetDevice;
  return String(prevDevice ?? '') === String(deviceId ?? '') && String(prev.command ?? '') === String(command ?? '')
    ? { value: prev.value }
    : {};
}
