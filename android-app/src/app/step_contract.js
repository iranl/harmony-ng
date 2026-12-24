// How a sequence step completes and what its failure does (docs/API.md 4.6: "complete", "verify",
// "on_fail"). No editor of this UI sets them, so a step that has them keeps them through an edit.

export function stepContract(step) {
  const kept = {};
  for (const key of ['complete', 'verify', 'on_fail']) {
    if (step && step[key] !== undefined && step[key] !== null) kept[key] = step[key];
  }
  return kept;
}

// The fields of a step read as prev and saved with this type, device and command. For another
// command they go: they say what the old one did to its device, and the Hub would refuse them.
export function keptContract(prev, type, deviceId, command) {
  const wasDelay = prev?.type === 'Delay';
  if (!prev || wasDelay !== (type === 'Delay')) return {};
  const same = wasDelay ||
    (String(prev.deviceId ?? '') === String(deviceId ?? '') && String(prev.command ?? '') === String(command ?? ''));
  return same ? stepContract(prev) : {};
}
