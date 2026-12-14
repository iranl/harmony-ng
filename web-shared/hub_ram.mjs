// Connected display only. A present but unrecognized total stays unknown.
export function hubRam(status, legacy) {
  const source = status && typeof status === 'object' && !('mem_total_kb' in status) && status.role === 'admin' &&
    status.auth_enabled !== false && status.hub_id && status.hub_id !== 'unknown' &&
    (!legacy?.hub_id || status.hub_id === legacy.hub_id) &&
    (!legacy?.hub_name || status.hub_name === legacy.hub_name) ? legacy : status;
  const kb = source?.mem_total_kb;
  if (Number.isInteger(kb)) {
    if (kb >= 24576 && kb <= 32768) return '32 MB RAM';
    if (kb >= 57344 && kb <= 65536) return '64 MB RAM';
  }
  return 'RAM unknown';
}
