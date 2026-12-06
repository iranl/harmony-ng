const ID = /^[A-Za-z0-9_-]{1,31}$/;
const SCREEN_MODELS = new Set(['touch', 'ultimate', 'ultimate_one', 'ultimate_home', 'elite', '950']);

export function handsetIrChoices(status) {
  return (status?.slots || []).filter(s => Number.isInteger(s.slot) && s.slot >= 1 && s.slot <= 6 && s.active)
    .filter(s => s.has_screen === true && SCREEN_MODELS.has(s.model) && ID.test(s.remote_id || ''))
    .map(s => ({
      value: `handset:${s.slot}:${s.remote_id}`,
      label: `Slot ${s.slot} — ${s.model_name || s.name || 'Handset'}`,
      disabled: false,
    }));
}

export function handsetIrValue(device) {
  if (Number(device.irRemoteSlot) > 0 && ID.test(device.irRemoteId || ''))
    return `handset:${Number(device.irRemoteSlot)}:${device.irRemoteId}`;
  return 'IR';
}

export function handsetIrTarget(value, choices) {
  if (value === 'IR') return { irRemoteSlot: 0, irRemoteId: '', touchLocalIr: false };
  if (!choices.some(c => c.value === value && !c.disabled)) throw new Error('Choose an available handset slot.');
  const match = /^handset:([1-6]):([A-Za-z0-9_-]{1,31})$/.exec(value);
  if (!match) throw new Error('Invalid handset identity.');
  return { irRemoteSlot: Number(match[1]), irRemoteId: match[2], touchLocalIr: true };
}
