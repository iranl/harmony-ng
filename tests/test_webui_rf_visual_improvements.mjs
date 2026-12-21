import assert from 'node:assert/strict';
import { installFakeDom, allowJsonImports, makeChecker } from './webui_fake_dom.mjs';

const { body } = installFakeDom();
await allowJsonImports();
const t = makeChecker('Web UI (android-app): RF remote visual & functional improvements');

const { HarmonyAppRemotesRf } = await import('../android-app/src/app/app_remotes_rf.js');
const { HarmonyAppRemotesScreen } = await import('../android-app/src/app/app_remotes_screen.js');

const quietAlert = globalThis.alert;
globalThis.alert = () => {};

function el(tag, id) {
  let n = document.getElementById(id);
  if (!n) {
    n = document.createElement(tag);
    n.setAttribute('id', id);
    body.appendChild(n);
  }
  return n;
}

const DEVICES = [
  { id: '1', name: 'TV', commands: [{ name: 'PowerToggle' }, { name: '1' }, { name: '2' }, { name: 'Dash' }, { name: 'Enter' }] },
  { id: '2', name: 'AVR', commands: [{ name: 'VolumeUp' }, { name: 'Mute' }] }
];

function setupDom() {
  for (const id of [
    'rfConfigModal', 'rfConfigTitle', 'rfConfigSlot', 'rfCfgNoScreen', 'rfCfgPhysicalNav',
    'rfCfgTouch', 'rfCfgTouchSens', 'rfCfgConfirmAct', 'rfCfgCapButtons', 'rfCfgBtnBacklight',
    'rfCfgFontSize', 'rfCfgNumpadEnabled', 'rfCfgBrightness', 'rfCfgTimeout',
    'rfCfgNightStart', 'rfCfgNightEnd', 'rfCfgGyro', 'rfCfgHomeLayout',
    'rfCfgLanguage', 'rfCfgPowerDebug', 'rfCfgNavKey', 'rfCfgNavMode', 'rfConfigSaveBtn',
    'rfCopySlotModal', 'rfCopySourceSelect', 'rfCopyMappingsChk', 'rfCopySettingsWrap',
    'rfCopySettingsChk', 'rfCopyNonComparableNote',
    'remoteContextMode', 'remoteActivitySelect', 'remoteDeviceSelect', 'remoteNumpadPanel',
    'remoteActNumpadEnabled', 'remoteNumpadDisabledHint', 'remoteActNumpadDevice', 'remoteActStartPage', 'remoteActStartPageRow',
    'remoteSectionFavorites', 'remoteFavEnabledChk', 'remoteFavIconOnlyChk', 'remoteFavGridPreview',
    'remoteFavoritesList', 'remoteScreenButtonsList', 'remoteScreenPreview', 'remoteScreenTitle',
    'remoteScreenSubtitle', 'remoteScreenDeviceNote', 'remoteBtnInfo', 'remotePresetDevice',
    'remoteNumpadPresetDevice', 'remoteNumpadPresetRow', 'remoteGesturePanel', 'remoteGestureGrid',
    'remoteGestureUpdateHint', 'remoteScreenDeviceScopeRow', 'remoteScreenActivitiesPreview',
    'remoteScreenCommandsPreview', 'remoteScreenNumpadPreview', 'remoteScreenSettingsPreview',
    'remoteScreenTopBarTitle', 'remoteScreenCarouselNav', 'remoteScreenFooter'
  ]) {
    const tag = (id.endsWith('Select') || id.endsWith('Device') || id.startsWith('rfCfg')) && id !== 'rfCfgNoScreen'
      ? (id.includes('Layout') || id.includes('Size') || id.includes('Enabled') || id.includes('Lang') || id.includes('Night') ? 'select' : 'input')
      : id === 'remoteActStartPage' ? 'select'
      : (id.endsWith('Chk') || id === 'remoteActNumpadEnabled' ? 'input' : 'div');
    const n = el(tag, id);
    if (tag === 'input' && (id.endsWith('Chk') || id === 'remoteActNumpadEnabled')) n.type = 'checkbox';
  }
}

setupDom();

await t.check('RF remote config modal populates and saves fontSize and numpadEnabled', async () => {
  const savedPosts = [];
  const rfApp = Object.create(HarmonyAppRemotesRf.prototype);
  rfApp.client = {
    async request(url, opts) {
      if (url.startsWith('/api/rf/remote-config') && (!opts || !opts.method || opts.method === 'GET')) {
        return { fontSize: 'large', numpadEnabled: false, physicalNavEnabled: true };
      }
      savedPosts.push({ url, body: JSON.parse(opts.body) });
      return { ok: true };
    }
  };
  rfApp.loadRemoteView = async () => {};
  await rfApp.openRfConfigModal(1);
  assert.equal(document.getElementById('rfCfgFontSize').value, 'large');
  assert.equal(document.getElementById('rfCfgNumpadEnabled').value, '0');
  document.getElementById('rfCfgFontSize').value = 'xlarge';
  document.getElementById('rfCfgNumpadEnabled').value = '1';
  await rfApp.saveRfConfig();
  assert.equal(savedPosts.length, 1);
  assert.equal(savedPosts[0].body.fontSize, 'xlarge');
  assert.equal(savedPosts[0].body.font_size, 2);
  assert.equal(savedPosts[0].body.numpadEnabled, true);
});

const populatedMap = async () => ({ activities: { '7': { Home: { command: 'Home' } } } });

const { emptyMap } = await import('../android-app/src/empty-map.js');

await t.check('legacy envelopes, real bindings and screenless copy filtering', async () => {
  const legacy = { ok: true, mappings: [], activities: {}, devices: {}, remote: 'Touch', layers: { a: {} } };
  assert.equal(emptyMap(legacy), true);
  assert.equal(emptyMap({ ...legacy, layers: { a: { Home: {} } } }), false);
  assert.equal(emptyMap({ ...legacy, devices: { a: { Tap: {} } } }, true), true);
  const deviceOnly = { devices: { '1': { VolumeMute: { action: 'device_cmd', command: 'Mute' } } } };
  assert.equal(emptyMap(deviceOnly, true), true);
  assert.equal(emptyMap(deviceOnly), false);
  for (const key of ['screen_buttons', 'favorites', 'favoritesEnabled', 'favoritesIconOnly', 'numpadFirst', 'startPage',
    'SwipeUp', 'SwipeDown', 'SwipeLeft', 'SwipeRight', 'Tap', 'icon']) {
    const map = { ...legacy, activities: { a: { [key]: [1] } } };
    assert.equal(emptyMap(map), false, key);
    assert.equal(emptyMap(map, true), true, key);
    assert.equal(emptyMap({ activities: { a: { [key]: [1], Home: {} } } }, true), false);
  }
  assert.equal(emptyMap({ activities: { a: { unknown: [] } } }), false);
});

function copyEditor() {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 2;
  app.client = { getRFMapping: populatedMap, async copyRFMapping() { app.writes++; } };
  app.writes = app.reloads = 0;
  app.loadRemoteView = async () => { app.reloads++; };
  app.copySlotMappings();
  return app;
}

await t.check('source reads stop on changes, failed responses and cancellation', async () => {
  for (const change of [
    app => { app.client = {}; },
    app => { app.selectedRemoteSlot = 3; },
    () => { document.getElementById('rfCopyMappingsChk').checked = false; },
    () => { document.getElementById('rfCopySettingsChk').checked = true; },
    app => { document.getElementById('rfCopySourceSelect').value = '3'; app.updateCopySlotNote(); }
  ]) {
    const app = copyEditor();
    const pending = app.confirmCopySlotModal();
    change(app);
    await pending;
    assert.equal(app.writes, 0);
  }
  const app = copyEditor();
  app.client.getRFMapping = async () => { throw new Error('cancelled read'); };
  const pending = app.confirmCopySlotModal();
  app.closeCopySlotModal();
  await pending;
  assert.ok(!document.getElementById('toastContainer')?.children.some(c => c.innerHTML.includes('cancelled read')));
  assert.equal(app.writes, 0);
});

await t.check('only one submit, and a posted copy survives a dialog change but stays on its Hub and slot', async () => {
  for (const change of ['close', 'source', 'slot', 'client', 'failure']) {
    const app = copyEditor();
    let finish;
    app.client.copyRFMapping = () => {
      app.writes++;
      return new Promise((resolve, reject) => { finish = () => change === 'failure' ? reject(new Error('write failed')) : resolve({}); });
    };
    const first = app.confirmCopySlotModal();
    const second = app.confirmCopySlotModal();
    await Promise.resolve();
    assert.equal(app.writes, 1);
    if (change === 'source') app.updateCopySlotNote();
    else app.closeCopySlotModal();
    if (change === 'slot') app.selectedRemoteSlot = 3;
    if (change === 'client') app.client = {};
    finish();
    await Promise.all([first, second]);
    assert.equal(app.reloads, ['close', 'source'].includes(change) ? 1 : 0, change);
    if (change === 'failure') assert.ok(document.getElementById('toastContainer').children.some(c => c.innerHTML.includes('write failed')));
  }
});

await t.check('screenless copy rejects a screen-only source', async () => {
  const app = copyEditor();
  app.remoteIsScreenless = true;
  app.client.getRFMapping = async () => ({ activities: { a: { Tap: {}, screen_buttons: [1] } } });
  await app.confirmCopySlotModal();
  assert.equal(app.writes, 0);
});

await t.check('empty-map notice follows pairing, read failure and saved edits', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  const notice = el('div', 'rfEmptyMapNotice');
  app.selectedRemoteSlot = 2;
  app.remoteMapData = { activities: {} };
  for (const [slots, error, visible] of [[[1], null, false], [[2], null, false], [[1, 2], 'offline', false], [[1, 2], null, true]]) {
    app.rfActiveSlots = slots;
    app.remoteMapLoadError = error;
    app.updateEmptyMapNotice();
    assert.equal(notice.style.display, visible ? 'block' : 'none');
  }
  app.client = { async saveRFMapping() {} };
  app.remoteMapData = await populatedMap();
  await app.saveAllRemoteMappings();
  assert.equal(notice.style.display, 'none');
});

await t.check('an outdated slot load cannot replace the current notice or controls', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  const notice = el('div', 'rfEmptyMapNotice');
  app.selectedRemoteSlot = 2;
  app.activitiesData = { activities: [] };
  app.inventory = { devices: [] };
  app.client = {
    async getServices() { return {}; },
    async getRfStatus() {
      return { slots: [1, 2].map(slot => ({ slot, address: String(slot), active: true, has_screen: false })) };
    },
    async request() { return {}; }
  };
  app.loadRemoteMap = async () => {
    app.remoteMapData = { activities: {} };
    app.selectedRemoteSlot = 1;
  };
  let refreshed = false;
  app.refreshRemoteLayerControls = () => { refreshed = true; };
  app.selectRemoteButton = app.updateRemoteButtonStates = () => {};
  await app.loadRemoteView();
  assert.equal(refreshed, false);
  assert.equal(notice.style.display, 'none');
  app.loadRemoteMap = async () => {};
  await app.loadRemoteView();
  assert.equal(refreshed, true);
  assert.equal(notice.style.display, 'block');
});

await t.check('an empty or unreadable source never replaces the target map', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 2;
  app.rfCopySlotsMeta = [1, 2].map(slot => ({ slot, active: true, hasScreen: true, name: 'Touch' }));
  const writes = [];
  let reads = 0;
  let source;
  app.client = {
    async getRFMapping(slot) {
      reads++;
      assert.equal(slot, 1);
      if (source instanceof Error) throw source;
      return source;
    },
    async copyRFMapping(from, to, options) { writes.push({ from, to, options }); }
  };
  app.loadRemoteView = async () => {};
  app.copySlotMappings();
  for (source of [{ ok: false }, { ok: true, mappings: [], activities: {}, devices: {} }, { ok: true, mappings: [] }, { activities: {}, devices: {} },
    { activities: { '7': { screen_buttons: [], favorites: [] } } }, null, new Error('offline')]) {
    await app.confirmCopySlotModal();
    assert.equal(writes.length, 0);
    assert.equal(document.getElementById('rfCopySlotModal').style.display, 'flex');
  }
  assert.equal(reads, 7);
  document.getElementById('rfCopyMappingsChk').checked = false;
  document.getElementById('rfCopySettingsChk').checked = true;
  await app.confirmCopySlotModal();
  assert.equal(reads, 7);
  assert.equal(writes.length, 1);
  assert.equal(writes[0].options.copySettings, true);
  assert.equal(writes[0].options.copyMappings, false);
});

await t.check('closing the copy dialog during the map read cancels the copy', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 2;
  let writes = 0;
  app.client = { getRFMapping: populatedMap, async copyRFMapping() { writes++; } };
  app.loadRemoteView = async () => {};
  app.copySlotMappings();
  const pending = app.confirmCopySlotModal();
  app.closeCopySlotModal();
  await pending;
  assert.equal(writes, 0);
});

await t.check('copySlotMappings lists comparable & non-comparable slots and sends targetHasScreen', async () => {
  const copyCalls = [];
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 2; // Companion (screenless)
  app.remoteIsScreenless = true;
  app.rfCopySlotsMeta = [
    { slot: 1, active: true, name: 'Harmony Elite', hasScreen: true },
    { slot: 2, active: true, name: 'Harmony Companion', hasScreen: false }
  ];
  app.client = {
    getRFMapping: populatedMap,
    async copyRFMapping(from, to, opts) { copyCalls.push({ from, to, opts }); return { ok: true }; }
  };
  app.loadRemoteView = async () => {};
  app.copySlotMappings();
  const sel = document.getElementById('rfCopySourceSelect');
  assert.equal(sel.value, '1', 'screen source slot is offered for screenless destination slot');
  assert.equal(document.getElementById('rfCopyNonComparableNote').style.display, 'block',
    'shows non-comparable copy notice when copying touchscreen -> screenless');
  document.getElementById('rfCopyMappingsChk').checked = true;
  await app.confirmCopySlotModal();
  assert.equal(copyCalls.length, 1);
  assert.deepEqual(copyCalls[0], {
    from: 1,
    to: 2,
    opts: { copyMappings: true, copySettings: false, targetHasScreen: false }
  });
});

await t.check('copy to a screen remote offers settings only from a paired screen remote', async () => {
  const copyCalls = [];
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 1;
  app.remoteIsScreenless = false;
  app.rfCopySlotsMeta = [
    { slot: 1, active: true, name: 'Harmony Elite', hasScreen: true },
    { slot: 2, active: true, name: 'Harmony Companion', hasScreen: false },
    { slot: 3, active: false, name: 'Slot 3', hasScreen: true },
    { slot: 4, active: true, name: 'Harmony Ultimate', hasScreen: true }
  ];
  app.client = {
    getRFMapping: populatedMap,
    async copyRFMapping(from, to, opts) { copyCalls.push({ from, to, opts }); return { ok: true }; }
  };
  app.loadRemoteView = async () => {};
  app.copySlotMappings();
  const sel = document.getElementById('rfCopySourceSelect');
  const wrap = document.getElementById('rfCopySettingsWrap');
  const chk = document.getElementById('rfCopySettingsChk');
  for (const [slot, offered] of [['2', false], ['3', false], ['4', true]]) {
    sel.value = slot;
    app.updateCopySlotNote();
    assert.equal(wrap.style.display, offered ? 'flex' : 'none', `settings row for source slot ${slot}`);
    assert.equal(chk.checked, false, `settings ticked for source slot ${slot}`);
  }
  sel.value = '2';
  app.updateCopySlotNote();
  chk.checked = true; // hidden: not sent even when ticked
  document.getElementById('rfCopyMappingsChk').checked = true;
  await app.confirmCopySlotModal();
  assert.equal(copyCalls.length, 1);
  assert.equal(copyCalls[0].opts.copySettings, false, 'a Companion source copies no settings');
});

await t.check('copy: a warning only when settings were asked for and the Hub had none to copy', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 1;
  app.remoteIsScreenless = false;
  app.rfCopySlotsMeta = [
    { slot: 1, active: true, name: 'Harmony Elite', hasScreen: true },
    { slot: 4, active: true, name: 'Harmony Ultimate', hasScreen: true }
  ];
  let copied = false;
  app.client = { getRFMapping: populatedMap, async copyRFMapping() { return { ok: true, copiedMappings: true, copiedSettings: copied }; } };
  app.loadRemoteView = async () => {};
  const toasts = () => (document.getElementById('toastContainer')?.children || [])
    .map(c => `${c.className} ${c.innerHTML} ${c.textContent}`).join('\n');
  // [settings ticked, Hub's copiedSettings]: a map-only copy also gets copiedSettings false
  for (const [askSettings, settingsCopied] of [[true, false], [true, true], [false, false]]) {
    copied = settingsCopied;
    const container = document.getElementById('toastContainer');
    if (container) container.textContent = '';
    app.copySlotMappings();
    document.getElementById('rfCopySourceSelect').value = '4';
    app.updateCopySlotNote();
    document.getElementById('rfCopySettingsChk').checked = askSettings;
    document.getElementById('rfCopyMappingsChk').checked = true;
    await app.confirmCopySlotModal();
    const html = toasts();
    if (!askSettings) {
      assert.ok(html.includes('toast-success') && !html.includes('toast-warning'),
        'map-only copy: the success toast, no settings warning');
    } else if (settingsCopied) {
      assert.ok(html.includes('toast-success') && !html.includes('toast-warning'), 'settings copied: the success toast');
    } else {
      assert.ok(html.includes('toast-warning') && html.includes('no settings stored'),
        'copiedSettings false: a warning that no settings were copied');
    }
  }
});

await t.check('screen buttons render float-left 100/50/33 widths and confirm flags', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.selectedRemoteSlot = 1;
  app.remoteContextMode = 'activity';
  app.remoteSelectedActivityId = '10';
  app.remoteIsScreenless = false;
  app.inventory = { devices: DEVICES, activities: [{ id: '10', name: 'Watch TV' }] };
  app.remoteConfig = { numpadEnabled: true };
  app.remoteMapData = {
    activities: {
      '10': {
        screen_buttons: [
          { label: 'Full', width: 100, deviceId: '1', command: '1', confirm: true },
          { label: 'HalfA', width: 50, deviceId: '1', command: '2' },
          { label: 'ThirdA', width: 33, icon: 'star', iconOnly: true, deviceId: '2', command: 'Mute' }
        ],
        numpadDevice: '1',
        numpadFirst: true,
        favoritesEnabled: true,
        favoritesIconOnly: false,
        favorites: Array.from({ length: 14 }, (_, i) => ({ label: `Fav${i + 1}`, deviceId: '1', command: '1', confirm: i === 0 }))
      }
    },
    devices: {}
  };
  app.renderRemoteScreenButtons();
  const prevHtml = document.getElementById('remoteScreenPreview').innerHTML;
  assert.ok(prevHtml.includes('w-100'), 'renders 100% tile class');
  assert.ok(prevHtml.includes('w-50'), 'renders 50% float-left tile class');
  assert.ok(prevHtml.includes('w-33'), 'renders 33% float-left tile class');
  assert.ok(prevHtml.includes('is-confirm'), 'renders confirm highlight class on screen button');
  app.updateRemoteButtonStates();
  assert.equal(document.getElementById('remoteActNumpadDevice').value, '1', 'restores per-activity numpadDevice');
  assert.equal(document.getElementById('remoteActNumpadEnabled').checked, true);
  const start = document.getElementById('remoteActStartPage');
  assert.equal(start.value, 'numpad', 'the numpadFirst of a map saved before startPage opens on the pad');
  app.setRemoteStartPage('favorites');
  assert.equal(app.remoteMapData.activities['10'].startPage, 'favorites', 'a start page is saved as startPage');
  assert.ok(!('numpadFirst' in app.remoteMapData.activities['10']), 'and replaces numpadFirst');
  app.updateRemoteButtonStates();
  assert.equal(start.value, 'favorites', 'restores per-activity startPage');
  app.setRemoteStartPage('commands');
  assert.ok(!('startPage' in app.remoteMapData.activities['10']), 'the commands: no startPage');
  app.updateRemoteButtonStates();
  assert.equal(start.value, 'commands');
  app.remoteMapData.activities['10'].startPage = 'gestures';
  app.updateRemoteButtonStates();
  assert.equal(start.value, 'commands', 'an unknown startPage shows the commands, as the remote opens them');
  const favPrev = document.getElementById('remoteFavGridPreview').innerHTML;
  assert.ok(favPrev.includes('+2'), 'shows scroll indicator when favorites > 12');
  assert.ok(favPrev.includes('is-confirm'), 'marks confirm-flagged favorite in grid preview');
});

await t.check('pruneDefaultDeviceScreenButtons preserves width/iconOnly/confirm edits', async () => {
  const app = Object.create(HarmonyAppRemotesScreen.prototype);
  app.inventory = {
    devices: [
      { id: '1', name: 'TV', commands: [{ name: 'PowerOn' }, { name: 'Mute' }] },
      { id: '2', name: 'AVR', commands: [{ name: 'VolumeUp' }] }
    ]
  };
  app.remoteMapData = {
    activities: {},
    devices: {
      '1': {
        screen_buttons: [
          { label: 'PowerOn', command: 'PowerOn', deviceId: '1', width: '50%', iconOnly: true },
          { label: 'Mute', command: 'Mute', deviceId: '1' }
        ]
      },
      '2': {
        screen_buttons: [
          { label: 'VolumeUp', command: 'VolumeUp', deviceId: '2' }
        ]
      }
    }
  };
  app.pruneDefaultDeviceScreenButtons();
  assert.ok(Array.isArray(app.remoteMapData.devices['1']?.screen_buttons),
    'keeps device screen_buttons when width or iconOnly is customized');
  assert.equal(app.remoteMapData.devices['2'], undefined,
    'prunes unmodified default device screen_buttons');
});

globalThis.alert = quietAlert;
await t.check('a remote older than 2.4.0 (needs_usb): the update block names USB, without the RF button', async () => {
  const { t: tr } = await import('../android-app/src/i18n.js');
  const wrap = el('div', 'rfSlot3UpdateWrap');
  const btn = el('button', 'rfSlot3UpdateBtn');
  const note = el('div', 'rfSlot3OtaStatus');
  wrap.style.display = 'none';
  note.style.display = 'none';
  const app = Object.create(HarmonyAppRemotesRf.prototype);
  app.latestRemoteVersion = '4.1.0';
  const slot = extra => ({ slots: [{ slot: 3, active: true, has_screen: true, model: 'elite', name: 'Elite',
    address: 'AA', sw_version: '2.3.0', ota_available: false, needs_usb: true, ...extra }] });
  app.renderRfSlotCard(slot({}), 3);
  assert.equal(wrap.style.display, 'block');
  assert.equal(btn.style.display, 'none');
  assert.equal(note.style.display, 'block');
  assert.equal(note.textContent, tr('remote_needs_usb_update'));
  // after the USB update: an update offered shows the button again, and the notice goes
  app.renderRfSlotCard(slot({ sw_version: '4.0.0', ota_available: true, needs_usb: false }), 3);
  assert.equal(wrap.style.display, 'block');
  assert.notEqual(btn.style.display, 'none');
  assert.equal(note.style.display, 'none');
  assert.equal(note.textContent, '');
  // nothing offered and no USB needed: no block
  app.renderRfSlotCard(slot({ sw_version: '4.1.0', ota_available: false, needs_usb: false }), 3);
  assert.equal(wrap.style.display, 'none');
});

t.finish();
