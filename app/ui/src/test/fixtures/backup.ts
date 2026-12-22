/**
 * A full backup with its passwords, as `GET /export/bundle?secrets=1` gives it (docs/API.md 9.1)
 * and every older one is, with placeholder names, addresses and keys only.
 */
export function bundleFixture(): Record<string, unknown> {
  return {
    version: 1,
    timestamp: 1_797_000_000,
    devices: {
      devices: [
        { id: '101', name: 'Test TV', type: 'Television' },
        { id: '102', name: 'Test Receiver', type: 'AVReceiver' },
      ],
    },
    activities: { activities: [{ id: '1', name: 'Watch TV' }] },
    settings: { hub_name: 'Test Hub', timezone: 'Europe/Amsterdam' },
    mqtt: { enabled: true, host: 'broker.example.com', port: 1883 },
    wifi: 'network={\n  ssid="placeholder"\n}\n',
    network: '# No static ethernet configured (DHCP active)\n',
    bt_remote_map: { remote: { name: 'Homatics B25' }, activities: {} },
    rf_slot_map: '1 2 3 4 5 6',
    hub_id: '20000101000000-000000',
    btstack_keys: 'AAAA',
  };
}

/** The same backup as `GET /export/bundle` gives it: without the passwords and keys. */
export function safeBundleFixture(): Record<string, unknown> {
  const bundle: Record<string, unknown> = bundleFixture();
  delete bundle.wifi;
  delete bundle.btstack_keys;
  return {
    ...bundle,
    secrets_left_out: [
      { section: 'wifi' },
      { section: 'btstack_keys' },
      { section: 'mqtt', field: 'password' },
      { section: 'devices', id: '101', name: 'Test TV', field: 'httpPassword' },
      { section: 'devices', id: '101', name: 'Test TV', field: 'httpHeaders.Cookie' },
    ],
  };
}
