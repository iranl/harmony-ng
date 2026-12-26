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

// An If step (docs/API.md 4.6c): its condition and its two branches. No editor of this UI makes or
// changes one, so it goes back to the Hub as it came.
export function isIfStep(step) {
  return String(step?.type ?? '').toLowerCase() === 'if';
}

// The steps of a sequence with those in the branches of its If steps, each If before them
export function allSteps(steps) {
  if (!Array.isArray(steps)) return [];
  return steps.flatMap(s => (isIfStep(s) ? [s, ...allSteps(s.then), ...allSteps(s.else)] : [s]));
}
