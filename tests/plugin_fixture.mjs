import assert from 'node:assert/strict';

export const device = { id: 'dusk', name: 'Cinéma', running: true, enabled: true, size_bytes: 2048,
  device_definition: { display_name: 'Screen', default_commands: [{ name: 'Play' }] } };
export const remote = { id: 'keypad', name: 'Studio pad', manifest: {
  kind: 'remote', remote_definition: { buttons: { A: 'Play', B: 'Pause' },
    mapper: { version: 1, labels: { Play: 'Cue', Pause: 'Hold' } } } } };
export const make = (cls, type = 'div') => {
  const node = document.createElement(type);
  node.className = cls;
  return node;
};
export const release = { id: 'studio', version: '2', download_url: 'https://example.invalid/plugin.tar.gz', sha256: '4'.repeat(64) };

export async function checkInstallDigest(createClient) {
  const stub = { postJson: (path, data) => {
    assert.equal(path, '/api/plugins/install');
    return data;
  } };
  const client = createClient(stub);
  assert.deepEqual(await client.installPlugin(release.download_url, false, release.sha256),
    { url: release.download_url, dev: false, sha256: release.sha256 });
  assert.deepEqual(await client.installPlugin('YQ==', false, release.sha256),
    { archive_base64: 'YQ==', sha256: release.sha256 });
}

export function installFixture() {
  let posts = 0, reads = 0;
  const old = { ...release, name: 'Studio', version: '1' };
  const client = {
    getPlugins: async () => {
      reads++;
      return { plugins: [posts ? release : old] };
    },
    getPluginMarketplace: async () => ({ marketplace: [release] }),
    installPlugin: async (...args) => {
      assert.deepEqual(args, [release.download_url, false, release.sha256]);
      posts++;
      return { ok: true };
    },
  };
  return { client, get posts() { return posts; }, get reads() { return reads; } };
}
