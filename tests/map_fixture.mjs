// Stable, paired RF slots and an administrator for editor DOM tests.
export function mapFixture(path, devices = []) {
  if (path === '/api/status') return { hub_id: 'fixture', role: 'admin' };
  if (path === '/api/plugins') return { plugins: [] };
  if (path === '/api/activities') return { activities: [] };
  if (path === '/api/inventory') return { devices };
  if (path === '/api/rf/status') return { running: true, slots: [1, 2, 3].map(slot =>
    ({ slot, active: true, remote_id: 'fixture-' + slot, model: 'elite' })) };
  return { ok: true };
}
