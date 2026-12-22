// Kernel module packages in the legacy web UI (android-app/, docs/KERNEL_PACKAGES.md): the USB
// Wi-Fi adapter's drivers on the Network page (installing, installed, restart, retry, and the
// one-click update when the drivers come with a newer system) and the USB storage card (its
// drivers come first, the update when they need a newer system).
// Runs in Node with a stand-in DOM and a stubbed client: no browser, no Hub.
import assert from 'node:assert/strict';
import { installFakeDom, makeChecker, tick, allowJsonImports, buttonByText } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
globalThis.location.hash = '';

const { HarmonyAppSettingsSystem } = await import('../android-app/src/app/app_settings_system.js');
const check = makeChecker('Legacy UI: kernel module packages');

function page(adapterOn) {
  for (const n of [...body.walk()]) if (n.id && /^(usbWifi|usbStorage)/.test(n.id) && n.parentNode) n.parentNode.removeChild(n);
  const add = (tag, id, props = {}) => { const el = document.createElement(tag); el.id = id; Object.assign(el, props); body.appendChild(el); return el; };
  add('input', 'usbWifiAdapterToggle', { type: 'checkbox', checked: adapterOn });
  const box = add('div', 'usbWifiPackage');
  box.style.display = 'none';
  return { box, state: add('span', 'usbWifiPackageState'), actions: add('div', 'usbWifiPackageActions'),
           usbStatus: add('span', 'usbStorageStatus'), usbActions: add('div', 'usbStorageActions') };
}

function app(kpkg, usb) {
  const a = Object.create(HarmonyAppSettingsSystem.prototype);
  a.calls = [];
  a.client = {
    getKernelPackages: async () => { if (!kpkg) throw new Error('404'); return kpkg; },
    kernelPackageAction: async (action, name) => { a.calls.push(['kpkg', action, name]); return { ok: true }; },
    getUsbStorage: async () => usb,
    usbStorageAction: async (action) => { a.calls.push(['usb', action]); return { ok: true }; },
  };
  a.installSoftwareUpdate = async () => { a.calls.push(['update']); };
  return a;
}

const wifi = (extra) => ({ ok: true, build: '0123456789abcdef', busy: false, message: '',
  packages: [{ name: 'usb-storage', installed: false, needed: false }, { name: 'usb-wifi', installed: false, needed: false, ...extra }] });

await check.check('nothing shown for an older Hub, or with the switch off and no adapter', async () => {
  let p = page(true);
  await app(null).refreshUsbWifiPackage();
  assert.equal(p.box.style.display, 'none');
  p = page(false);
  await app(wifi({})).refreshUsbWifiPackage();
  assert.equal(p.box.style.display, 'none');
});

await check.check('installing in the background, then installed with the restart hint', async () => {
  let p = page(true);
  const a = app({ ...wifi({}), busy: true });
  await a.refreshUsbWifiPackage();
  clearTimeout(a._usbWifiPkgPoll);
  assert.equal(p.box.style.display, '');
  assert.match(p.state.textContent, /Installing/);
  p = page(true);
  await app(wifi({ installed: true, restart_needed: true })).refreshUsbWifiPackage();
  assert.match(p.state.textContent, /restart the Hub/);
});

await check.check('an adapter found without its drivers: Install sends the install', async () => {
  const p = page(false);
  const a = app({ ...wifi({ needed: true, reason: 'adapter', driver: 'rtw88_8822bu' }), failed: true, message: '[-] no network' });
  await a.refreshUsbWifiPackage();
  assert.match(p.state.textContent, /rtw88_8822bu/);
  assert.match(p.state.textContent, /no network/);
  const btn = buttonByText(p.actions, 'Install drivers');
  assert.ok(btn, 'Install button');
  await btn.fire('click');
  await tick(10);
  assert.deepEqual(a.calls, [['kpkg', 'install', 'usb-wifi']]);
});

await check.check('drivers of a newer system: one click updates the Hub', async () => {
  const p = page(true);
  const a = app({ ...wifi({}), failed: true, update_required: true });
  await a.refreshUsbWifiPackage();
  assert.match(p.state.textContent, /update the Hub/);
  await buttonByText(p.actions, 'Update the Hub').fire('click');
  await tick(10);
  assert.deepEqual(a.calls, [['update']]);
});

await check.check('USB storage: its drivers come first; a newer system: the update button', async () => {
  let p = page(false);
  await app(null, { ok: true, mode: 'flash', disks: [], busy: false, package: 'missing' }).refreshUsbStorage();
  assert.match(p.usbStatus.textContent, /downloaded from the update source first/);
  p = page(false);
  const a = app(null, { ok: true, mode: 'flash', disks: [], busy: false, package: 'missing', failed: true,
                        update_required: true, message: 'usb_storage: update_required: ...' });
  await a.refreshUsbStorage();
  assert.match(p.usbStatus.textContent, /update the Hub/);
  await buttonByText(p.usbActions, 'Update the Hub').fire('click');
  await tick(10);
  assert.deepEqual(a.calls, [['update']]);
});

await check.check('installed drivers nothing uses can be removed; a refusal is shown', async () => {
  let p = page(true);
  await app(wifi({ installed: true, used: true })).refreshUsbWifiPackage();
  assert.equal(buttonByText(p.actions, 'Remove drivers'), null, 'switch on: no Remove');
  p = page(false);
  let a = app(wifi({ installed: true, used: false }));
  await a.refreshUsbWifiPackage();
  assert.equal(p.box.style.display, '');
  await buttonByText(p.actions, 'Remove drivers').fire('click');
  await tick(10);
  assert.deepEqual(a.calls, [['kpkg', 'remove', 'usb-wifi']]);
  p = page(false);
  a = app(wifi({}), { ok: true, mode: 'flash', disks: [], busy: false, package: 'installed' });
  await a.refreshUsbStorage();
  await buttonByText(p.usbActions, 'Remove drivers').fire('click');
  await tick(10);
  assert.deepEqual(a.calls, [['kpkg', 'remove', 'usb-storage']]);
  a = app({ ...wifi({}), failed: true, message: '[-] uas is loaded' });
  await assert.rejects(() => a.removeKernelPackage('usb-storage'), /uas is loaded/);
});

check.finish();
