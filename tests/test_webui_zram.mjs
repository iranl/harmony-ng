// Tests ZRAM availability and usage rendering in both Legacy and Modular Web UI
import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.fetch = async () => { throw new Error('no hub in this test'); };
globalThis.location.hash = '';

const quiet = console.warn;
console.warn = () => {};
const { HarmonyAppSettingsSystem } = await import('../android-app/src/app/app_settings_system.js');
const i18n = await import('../android-app/src/i18n.js');
console.warn = quiet;

const t = makeChecker('Web UI ZRAM availability and usage');

await t.check('legacy UI: renders ZRAM available and usage when swap_total_kb > 0', async () => {
  i18n.setLanguage('en');
  const infoEl = document.createElement('pre');
  infoEl.id = 'sysInfoPre';
  body.appendChild(infoEl);

  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  app.client = {
    getSystemInfo: async () => ({
      ok: true,
      kernel: 'Linux 6.18',
      firmware: '4.15.600',
      uptime: '1h',
      loadavg: '0.10',
      mem_total_kb: 131072,
      mem_free_kb: 49152,
      mem_available_kb: 73728,
      zram_available: true,
      swap_total_kb: 16384,
      swap_free_kb: 16384,
      swap_used_kb: 0,
    }),
  };

  await app.refreshSystemInfo();
  assert.ok(infoEl.textContent.includes('ZRAM:'), 'ZRAM row present');
  assert.ok(infoEl.textContent.includes('Available'), 'ZRAM reported available');
  assert.ok(infoEl.textContent.includes('ZRAM Usage:'), 'ZRAM usage row present');
  assert.ok(infoEl.textContent.includes('0 MB / 16 MB (0%)'), 'ZRAM usage formatted correctly');
  body.removeChild(infoEl);
});

await t.check('legacy UI: renders ZRAM not available when disabled / stock kernel', async () => {
  i18n.setLanguage('en');
  const infoEl = document.createElement('pre');
  infoEl.id = 'sysInfoPre';
  body.appendChild(infoEl);

  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  app.client = {
    getSystemInfo: async () => ({
      ok: true,
      kernel: 'Linux 2.6.31',
      firmware: '4.15.250',
      uptime: '2h',
      loadavg: '0.01',
      mem_total_kb: 65536,
      mem_free_kb: 24576,
      mem_available_kb: 36864,
      zram_available: false,
      swap_total_kb: 0,
      swap_free_kb: 0,
    }),
  };

  await app.refreshSystemInfo();
  assert.ok(infoEl.textContent.includes('ZRAM:'), 'ZRAM row present');
  assert.ok(infoEl.textContent.includes('Not available'), 'ZRAM reported not available');
  assert.ok(!infoEl.textContent.includes('ZRAM Usage:'), 'no usage row when not available');
  body.removeChild(infoEl);
});

await t.check('legacy UI: follows language selection for ZRAM labels', async () => {
  i18n.setLanguage('de');
  const infoEl = document.createElement('pre');
  infoEl.id = 'sysInfoPre';
  body.appendChild(infoEl);

  const app = Object.create(HarmonyAppSettingsSystem.prototype);
  app.client = {
    getSystemInfo: async () => ({
      ok: true,
      kernel: 'Linux 6.18',
      firmware: '4.15.600',
      uptime: '1h',
      loadavg: '0.10',
      mem_total_kb: 131072,
      mem_free_kb: 49152,
      mem_available_kb: 73728,
      zram_available: true,
      swap_total_kb: 16384,
      swap_free_kb: 8192,
      swap_used_kb: 8192,
    }),
  };

  await app.refreshSystemInfo();
  assert.ok(infoEl.textContent.includes('ZRAM:'), 'ZRAM row in DE');
  assert.ok(infoEl.textContent.includes('Verf\u00fcgbar') || infoEl.textContent.includes('Verfügbar'), 'Verfügbar in DE');
  assert.ok(infoEl.textContent.includes('ZRAM-Nutzung:'), 'ZRAM-Nutzung row in DE');
  assert.ok(infoEl.textContent.includes('8 MB / 16 MB (50%)'), 'usage percentage calculated');
  body.removeChild(infoEl);
});

const { createView } = await import('../frontend/src/views/setup/system.js');
const { api } = await import('../frontend/src/api/index.js');

await t.check('modular UI: renders ZRAM card with usage in system view', async () => {
  api.getSystemInfo = async () => ({
    ok: true,
    version: '4.0.0',
    uptime: '2h',
    mem_total_kb: 131072,
    mem_free_kb: 49152,
    mem_available_kb: 73728,
    zram_available: true,
    swap_total_kb: 16384,
    swap_free_kb: 12288,
    swap_used_kb: 4096,
  });
  api.getSystemDisk = async () => ({ totalCombinedFreeMb: 10, totalCombinedMb: 30 });
  api.getStatus = async () => ({ ok: true });
  api.getUpdateStatus = async () => ({ build: { release: true } });
  api.getServices = async () => ({ rf: true, bt: true });
  api.getSettings = async () => ({ led_mode: 'green' });
  api.getLogs = async () => 'log';

  const view = createView();
  body.appendChild(view);
  await new Promise(r => setTimeout(r, 50));
  assert.ok(view.textContent.includes('Memory'), 'Memory card present');
  assert.ok(view.textContent.includes('56 / 128 MB (44%)'), 'Memory usage calculated and rendered');
  assert.ok(view.textContent.includes('ZRAM'), 'ZRAM card present');
  assert.ok(view.textContent.includes('4 / 16 MB (25%)'), 'ZRAM usage calculated and rendered');

  body.removeChild(view);
});

