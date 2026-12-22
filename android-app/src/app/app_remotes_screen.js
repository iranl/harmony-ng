import { emptyMap } from '../empty-map.js';
import { keptValue } from './binding_value.js';
import { HarmonyClient } from '../api.js';
import { getSavedHubs, saveHub, deleteHub, getActiveHub, setActiveHubId } from '../storage.js';
import { RemoteEngine } from '../remote-engine.js';
import {
  getHarmonyManufacturers,
  searchHarmonyManufacturers,
  fetchHarmonyModels,
  searchHarmonyModels,
  fetchHarmonyDeviceDetail,
  fetchHarmonyCodeset,
  mapHarmonyDeviceType,
  buildDeviceFromHarmony,
  parseIrText,
  loadIrdSource,
  rankIrdEntries,
  fetchIrdFile,
  sourceLabel,
  safeImportName
} from '../irdb.js';
import { t, setLanguage, getInitialLanguage, tf } from '../i18n.js';
import iconMetadata from '../icon-metadata.json';
import {
  initIconCache,
  hasCachedIcon,
  getCachedIconUrl,
  cacheIconFromUrl,
  syncIconsFromHub,
  syncIconsFromOta,
  getCachedIconsCount,
  clearIconCache,
  getAllCachedKeys
} from '../icon-cache.js';
import {
  APP_VERSION,
  stockIconsAvailable,
  stockIconBaseUrl,
  failedIconUrls,
  setStockIconBaseUrl,
  setStockIconsAvailable,
  escapeHtml,
  autoInvertDarkIcon,
  showToast,
  showConfirm,
  isCustomIcon,
  isDarkMonochromeIcon,
  getStockIconUrl,
  getActivityIconSvg,
  getRawActivityIconSvg,
  getScreenBtnIconSvg,
  getRawScreenBtnIconSvg,
  getDeviceIconSvg,
  getRawDeviceIconSvg
} from './app_icons_ui.js';
import { HarmonyAppRemotesB25 } from './app_remotes_b25.js';

const RF_SLOT_COUNT = 6; /* the Hub's remote slots (REMOTE_SLOT_MAX) */

// Auto-mapping: each key takes the first of its device command names the device has (in this
// order), compared without case, spaces or punctuation. PowerOffActivity is not here: hub_rf ends
// the activity on that key itself and never reads its mapping.
const STANDARD_KEY_ALIASES = {
  DirectionUp: ['up', 'directionup'],
  DirectionDown: ['down', 'directiondown'],
  DirectionLeft: ['left', 'directionleft'],
  DirectionRight: ['right', 'directionright'],
  Select: ['ok', 'select', 'enter'],
  Back: ['back', 'return', 'exit'],
  Exit: ['exit', 'cancel'],
  VolumeUp: ['volumeup', 'volup', 'vol up'],
  VolumeDown: ['volumedown', 'voldown', 'vol down'],
  VolumeMute: ['mute', 'volumemute'],
  ChannelUp: ['channelup', 'chup', 'pageup'],
  ChannelDown: ['channeldown', 'chdown', 'pagedown'],
  Rewind: ['rewind', 'rev'],
  Play: ['play', 'playpause'],
  FastForward: ['fastforward', 'forward', 'ffwd'],
  Pause: ['pause', 'playpause'],
  Stop: ['stop'],
  Record: ['record', 'rec'],
  Menu: ['menu', 'topmenu', 'homemenu'],
  Info: ['info', 'display', 'guide'],
  Guide: ['guide', 'epg'],
  Red: ['red', 'colorred', 'buttonred'],
  Green: ['green', 'colorgreen', 'buttongreen'],
  Yellow: ['yellow', 'coloryellow', 'buttonyellow'],
  Blue: ['blue', 'colorblue', 'buttonblue']
};
// The number keys: "5", "Number5", "Num5", "Digit5"..., then Enter and the dash. The stock
// remote's number pad takes "-", ".", "*" or NumberPlus for the dash key and Enter, NumberEnter,
// "#" or ENT for Enter: the names a migrated stock config has (the same list as the new UI's
// remote-buttons.js)
const NUMBER_KEY_ALIASES = {
  ...Object.fromEntries([...Array(10).keys()].map(n => [`Number${n}`, [String(n), `number${n}`, `num${n}`, `digit${n}`]])),
  NumberEnter: ['numberenter', 'enter', 'ent', '#', 'ok'],
  NumberPlus: ['-', '.', '*', 'numberplus', 'dash', 'minus', 'hyphen', 'plusminus']
};
// Command names compared without case, spaces or punctuation; a name made of punctuation only
// ("-", "#") is kept as it is, trimmed
const normKeyName = s => {
  const text = String(s || '').trim().toLowerCase();
  return text.replace(/[^a-z0-9]/g, '') || text;
};

// Whether the remote in a slot (an entry of GET /api/rf/status slots) has the gesture screen: 'yes'
// when it reported it, 'no' for a remote whose software has none (an older one), 'unknown' for a
// slot with no remote yet, whose keys can be bound before it is paired
export const slotGestureScreen = slot => (slot?.active ? (slot.gestures === true ? 'yes' : 'no') : 'unknown');

// The "device" a screen button names when it starts the Hub's sleep timer instead of a command
const SLEEP_TIMER_TARGET = '__sleep_timer';

export class HarmonyAppRemotesScreen extends HarmonyAppRemotesB25 {
  async loadRemoteView() {
    // Check RF enabled status from backend
    try {
      const svcs = await this.client.getServices();
      const rfBanner = document.getElementById('rfDisabledBanner');
      const rfBadge = document.getElementById('rfStatusBadge');
      const rfPairBtn = document.getElementById('rfPairBtn');
      const rfUnpairBtn = document.getElementById('rfUnpairBtn');

      if (svcs && svcs.rf_enabled === false) {
        if (rfBanner) rfBanner.style.display = 'block';
        if (rfBadge) {
          rfBadge.textContent = t('badge_rf_disabled');
          rfBadge.className = 'badge';
          rfBadge.style.background = 'rgba(255,183,3,0.15)';
          rfBadge.style.color = 'var(--warning)';
        }
        if (rfPairBtn) rfPairBtn.disabled = true;
        if (rfUnpairBtn) rfUnpairBtn.disabled = true;
      } else {
        if (rfBanner) rfBanner.style.display = 'none';
        if (rfPairBtn) rfPairBtn.disabled = false;
        if (rfUnpairBtn) rfUnpairBtn.disabled = false;
      }
    } catch (e) {
      console.warn('Services check failed:', e);
    }

    // Query RF status to check paired slots & remote models
    let rfStatus = null;
    try {
      rfStatus = await this.client.getRfStatus();
    } catch (e) {
      console.warn('Failed to get RF status:', e);
    }

    const slotInfo = n => rfStatus?.slots?.find(s => s.slot === n);
    const slotActive = n => {
      const s = slotInfo(n);
      const addr = s?.address || s?.rf_address || '';
      return Boolean(s?.active && addr && addr !== 'None' && addr !== '00000000');
    };
    const activeSlots = (rfStatus?.slots || []).map(s => s.slot).filter(n => n >= 1 && slotActive(n)).sort((a, b) => a - b);
    this.rfActiveSlots = activeSlots;

    const slotBar = document.getElementById('rfRemoteSlotSelectorBar');
    const noRemotesMsg = document.getElementById('rfNoRemotesPairedMsg');
    const mappingContainer = document.getElementById('rfRemoteMappingContainer');

    // Every slot can be set up, also before a remote is paired there (pairing picks the slot)
    if (noRemotesMsg) noRemotesMsg.style.display = activeSlots.length === 0 ? 'block' : 'none';
    if (mappingContainer) mappingContainer.style.display = 'block';

    const pick = this.selectedRemoteSlot;
    if (!Number.isInteger(pick) || pick < 1 || pick > RF_SLOT_COUNT) this.selectedRemoteSlot = activeSlots[0] || 1;

    // A tab per slot, made here the first time
    if (slotBar) {
      slotBar.style.display = 'flex';
      for (let n = 1; n <= RF_SLOT_COUNT; n++) {
        let tab = document.getElementById(`rfSlotSelect${n}Btn`);
        if (!tab) {
          tab = document.createElement('button');
          tab.type = 'button';
          tab.className = 'segmented-btn';
          tab.id = `rfSlotSelect${n}Btn`;
          tab.dataset.slot = String(n);
          const lbl = document.createElement('span');
          lbl.id = `rfSlotSelect${n}Label`;
          tab.appendChild(lbl);
          tab.addEventListener('click', () => this.switchRemoteSlot(n));
          slotBar.appendChild(tab);
        }
        const lbl = document.getElementById(`rfSlotSelect${n}Label`);
        const name = activeSlots.includes(n) ? (slotInfo(n)?.name || tf('slot_n', { slot: n })) : tf('slot_n_empty', { slot: n });
        if (lbl) lbl.textContent = name;
        tab.style.display = '';
      }
      slotBar.querySelectorAll('.segmented-btn').forEach(tab => {
        tab.classList.toggle('active', Number(tab.dataset.slot) === this.selectedRemoteSlot);
      });
    }

    const curSlot = this.selectedRemoteSlot;
    const curSlotInfo = slotInfo(curSlot);
    const curModel = curSlotInfo?.model || 'unknown';
    const isScreenless = curModel === 'smart_control' || curModel === 'smart_keyboard' || curModel === 'companion' || curModel === 'usb_dongle' || curSlotInfo?.has_screen === false;

    // Toggle skin visual: touchscreen remote vs Screenless (Companion / Smart Control / Smart Keyboard)
    const remoteShell = document.getElementById('remoteShell');
    const compShell = document.getElementById('companionRemoteShell');
    const kbShell = document.getElementById('smartKeyboardShell');
    const isSmartKeyboard = curModel === 'smart_keyboard';
    if (remoteShell) remoteShell.style.display = isScreenless ? 'none' : 'flex';
    if (compShell) compShell.style.display = (isScreenless && !isSmartKeyboard) ? 'flex' : 'none';
    if (kbShell) kbShell.style.display = isSmartKeyboard ? 'flex' : 'none';
    this.remoteIsScreenless = isScreenless;
    this.remoteGestures = slotGestureScreen(curSlotInfo);
    const viewBar = document.getElementById('remoteScreenViewBar');
    if (viewBar && isScreenless) viewBar.style.display = 'none';

    // Toggle Smart Control vs Companion specific rows
    const isSmartControl = curModel === 'smart_control' || (curModel === 'unknown' && curSlotInfo?.name && curSlotInfo.name.includes('Smart'));
    const compHaRows = document.querySelectorAll('.comp-ha-row');
    const compPlaybackMidRows = document.querySelectorAll('.comp-playback-mid-row');
    const smartPlaybackTopRows = document.querySelectorAll('.smart-playback-top-row');
    compHaRows.forEach(el => el.style.display = isSmartControl ? 'none' : 'flex');
    compPlaybackMidRows.forEach(el => el.style.display = isSmartControl ? 'none' : 'flex');
    smartPlaybackTopRows.forEach(el => el.style.display = isSmartControl ? 'flex' : 'none');

    // Hide/show screen section
    const screenSec = document.getElementById('remoteSectionScreen');
    if (screenSec) screenSec.style.display = isScreenless ? 'none' : 'block';

    // Hide/show push to remote button (touchscreen remotes only)
    const pushBtn = document.getElementById('remotePushRemoteBtn');
    if (pushBtn) pushBtn.style.display = isScreenless ? 'none' : 'inline-block';

    // A remote without a screen cannot pick a device: its keys use the activity maps only
    const ctxSel = document.getElementById('remoteContextModeSelect');
    if (ctxSel?.parentNode) ctxSel.parentNode.style.display = isScreenless ? 'none' : '';
    if (isScreenless && this.remoteContextMode === 'device') {
      this.remoteContextMode = 'activity';
      if (ctxSel) ctxSel.value = 'activity';
      const aW = document.getElementById('remoteActivitySelectWrap');
      const dW = document.getElementById('remoteDeviceSelectWrap');
      const lW = document.getElementById('remoteLayerSelectWrap');
      if (aW) aW.style.display = 'block';
      if (dW) dW.style.display = 'none';
      if (lW) lW.style.display = 'none';
    }

    // Always show Copy From Slot button so users can copy from any comparable or non-comparable slot
    const copyBtn = document.getElementById('rfCopySlotMappingBtn');
    if (copyBtn) {
      this.rfCopySlotsMeta = Array.from({ length: RF_SLOT_COUNT }, (_, idx) => {
        const sNum = idx + 1;
        const inf = slotInfo(sNum);
        const m = inf?.model || 'unknown';
        const sLess = m === 'smart_control' || m === 'smart_keyboard' || m === 'companion' || m === 'usb_dongle' || inf?.has_screen === false;
        return { slot: sNum, active: slotActive(sNum), name: inf?.name || tf('slot_n', { slot: sNum }), hasScreen: !sLess };
      });
      const defaultSrc = activeSlots.find(n => n !== curSlot) || (curSlot === 1 ? 2 : 1);
      this.rfCopySourceSlot = defaultSrc;
      copyBtn.style.display = 'inline-block';
      copyBtn.textContent = `📋 ${t('copy_mappings_btn', 'Copy Mappings')}`;
    }


    const sel = document.getElementById('remoteActivitySelect');
    const prevActVal = this.remoteSelectedActivityId || sel?.value || '-1';
    const filteredActs = (this.activitiesData.activities || []).filter(a => {
      const idStr = String(a.id);
      const name = String(a.name || a.label || '').toLowerCase().replace(/\s+/g, '');
      return idStr !== '-1' && name !== 'poweroff';
    });
    if (sel) {
      sel.innerHTML = `<option value="-1">${t('off_idle_default')}</option>` +
        filteredActs.map(a => `<option value="${escapeHtml(a.id)}">${escapeHtml(a.name || a.label)}</option>`).join('');
      if (prevActVal && (prevActVal === '-1' || filteredActs.some(a => String(a.id) === String(prevActVal)))) {
        sel.value = prevActVal;
      }
      this.remoteSelectedActivityId = sel.value;
    }
    const tgtDev = document.getElementById('remoteTargetDevice');
    const presetDev = document.getElementById('remotePresetDevice');
    const tgtAct = document.getElementById('remoteTargetActivity');
    const devs = this.inventory.devices || [];
    if (tgtDev) tgtDev.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
    if (presetDev) presetDev.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
    // The number keys' device: the first one with commands for all ten digits, when there is one
    const numpadDev = document.getElementById('remoteNumpadPresetDevice');
    if (numpadDev) {
      const keep = numpadDev.value;
      numpadDev.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
      const hasDigits = d => [...Array(10).keys()].every(n => (d.commands || []).some(c => NUMBER_KEY_ALIASES[`Number${n}`].includes(String(c.name || '').toLowerCase().replace(/[^a-z0-9]/g, ''))));
      const pick = devs.some(d => String(d.id) === keep) ? keep : devs.find(hasDigits)?.id;
      if (pick !== undefined) numpadDev.value = String(pick);
    }
    if (tgtAct) tgtAct.innerHTML = filteredActs.map(a => `<option value="${escapeHtml(a.id)}">${escapeHtml(a.name || a.label)}</option>`).join('');
    const devSelect = document.getElementById('remoteDeviceSelect');
    if (devSelect) {
      devSelect.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
      if (this.remoteSelectedDeviceId && devs.some(d => String(d.id) === String(this.remoteSelectedDeviceId))) {
        devSelect.value = this.remoteSelectedDeviceId;
      } else if (devs.length > 0) {
        devSelect.value = devs[0].id;
        this.remoteSelectedDeviceId = devs[0].id;
      }
    }

    const notice = document.getElementById('rfEmptyMapNotice');
    if (notice) notice.style.display = 'none';
    await this.loadRemoteMap();
    if (curSlot !== this.selectedRemoteSlot) return;
    this.updateEmptyMapNotice();
    this.refreshRemoteLayerControls();

    try {
      this.remoteConfig = await this.client.request(`/api/rf/remote-config?slot=${this.selectedRemoteSlot || 1}`).catch(() => null);
    } catch (e) {
      this.remoteConfig = null;
    }

    // The screen preview lists devices the way the Hub's config push does: from devices.json,
    // whose command order and set differ from /api/inventory
    if (!isScreenless) {
      this.remoteDevices = (await this.client.request('/api/devices').catch(() => null))?.devices || null;
    }

    this.selectRemoteButton('Select', false);
    this.updateRemoteButtonStates();
    if (!isScreenless) {
      this.renderRemoteScreenButtons();
    }
  }

  async switchRemoteSlot(slot) {
    if (!Number.isInteger(slot) || slot < 1 || slot > RF_SLOT_COUNT) return;
    this.selectedRemoteSlot = slot;
    await this.loadRemoteView();
  }

  copySlotMappings() {
    const curSlot = this.selectedRemoteSlot || 1;
    const modal = document.getElementById('rfCopySlotModal');
    const srcSel = document.getElementById('rfCopySourceSelect');
    const mapChk = document.getElementById('rfCopyMappingsChk');
    if (!modal || !srcSel) return;

    const slotsMeta = this.rfCopySlotsMeta || Array.from({ length: RF_SLOT_COUNT }, (_, i) => ({
      slot: i + 1, active: false, name: tf('slot_n', { slot: i + 1 }), hasScreen: true
    }));
    const candidates = slotsMeta.filter(m => m.slot !== curSlot);
    srcSel.innerHTML = candidates.map(m => {
      const status = m.active ? '' : ` (${t('badge_empty')})`;
      return `<option value="${m.slot}">${escapeHtml(m.name)}${escapeHtml(status)}</option>`;
    }).join('');
    const def = candidates.find(m => m.active)?.slot || candidates[0]?.slot || (curSlot === 1 ? 2 : 1);
    srcSel.value = String(def);
    if (mapChk) mapChk.checked = true;
    this.updateCopySlotNote();
    modal.style.display = 'flex';
  }

  updateCopySlotNote() {
    this.pendingMapRead = null;
    const srcSel = document.getElementById('rfCopySourceSelect');
    const noteEl = document.getElementById('rfCopyNonComparableNote');
    const srcSlot = parseInt(srcSel?.value || '1', 10);
    const srcMeta = (this.rfCopySlotsMeta || []).find(m => m.slot === srcSlot);
    // Settings come only from a screen remote that is paired: an empty slot or a Companion has none
    const srcSettings = !this.remoteIsScreenless && (!srcMeta || (srcMeta.active && srcMeta.hasScreen));
    const setWrap = document.getElementById('rfCopySettingsWrap');
    const setChk = document.getElementById('rfCopySettingsChk');
    if (setWrap) setWrap.style.display = srcSettings ? 'flex' : 'none';
    if (setChk) setChk.checked = false; // Copy settings only by explicit choice.
    if (!noteEl) return;
    const showNote = Boolean(this.remoteIsScreenless && (!srcMeta || srcMeta.hasScreen));
    noteEl.style.display = showNote ? 'block' : 'none';
  }

  closeCopySlotModal() {
    this.pendingMapRead = null;
    const modal = document.getElementById('rfCopySlotModal');
    if (modal) modal.style.display = 'none';
  }

  async confirmCopySlotModal() {
    const curSlot = this.selectedRemoteSlot || 1;
    const fromSlot = parseInt(document.getElementById('rfCopySourceSelect')?.value || '1', 10);
    const copyMappings = Boolean(document.getElementById('rfCopyMappingsChk')?.checked);
    const copySettings = document.getElementById('rfCopySettingsWrap')?.style.display !== 'none' &&
      Boolean(document.getElementById('rfCopySettingsChk')?.checked);
    if (!copyMappings && !copySettings) {
      showToast(t('select_copy_option_err', 'Select at least one option to copy.'), 'warning');
      return;
    }
    if (this.pendingMapRead || this.pendingMapWrite) return;
    const client = this.client;
    const request = {};
    this.pendingMapRead = request;
    const current = () => this.pendingMapRead === request && client === this.client &&
      curSlot === (this.selectedRemoteSlot || 1);

    try {
      if (copyMappings) {
        // The Hub can return an empty default for a missing file. Copying it replaces the target.
        // The GET cannot see slot 1's pre-migration elite_remote_map.json fallback.
        // Refuse an ambiguous empty result rather than risk clearing the target.
        const source = await client.getRFMapping(fromSlot);
        if (!current()) return;
        if (copyMappings !== Boolean(document.getElementById('rfCopyMappingsChk')?.checked) ||
            copySettings !== (document.getElementById('rfCopySettingsWrap')?.style.display !== 'none' &&
              Boolean(document.getElementById('rfCopySettingsChk')?.checked))) return;
        if (!source || typeof source !== 'object' || Array.isArray(source) || source.ok === false)
          throw new Error(t('unexpected_reply'));
        if (emptyMap(source, this.remoteIsScreenless)) {
          showToast(t('empty_map_source'), 'warning');
          return;
        }
      }
      this.pendingMapWrite = request;
      const res = await client.copyRFMapping(fromSlot, curSlot, {
        copyMappings,
        copySettings,
        targetHasScreen: !this.remoteIsScreenless
      });
      // After the POST, dismissing the dialog cannot undo a completed copy.
      if (client !== this.client) return;
      if (this.pendingMapRead === request) this.closeCopySlotModal();
      // The Hub copies no settings from a slot it has none stored for (copiedSettings: false)
      if (copySettings && res && res.copiedSettings === false) {
        showToast(tf('copy_settings_none', { other: fromSlot, cur: curSlot }), 'warning');
      } else {
        showToast(tf('mappings_copied_slots', { other: fromSlot, cur: curSlot }), 'success');
      }
      if (curSlot === (this.selectedRemoteSlot || 1)) await this.loadRemoteView();
    } catch (err) {
      if (client !== this.client || (this.pendingMapWrite !== request && !current())) return;
      showToast(t('push_failed') + (err.message || err), 'danger');
    } finally {
      if (this.pendingMapRead === request) this.pendingMapRead = null;
      if (this.pendingMapWrite === request) this.pendingMapWrite = null;
    }
  }

  // Mirrors rf_keymap.c fallback_activity_obj(): "-1", then "default", then sole non-empty activity.
  fallbackActivityEntry() {
    const acts = this.remoteMapData?.activities;
    const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
    if (!isObj(acts)) return null;
    if ('-1' in acts) return isObj(acts['-1']) ? acts['-1'] : null;
    if ('default' in acts) return isObj(acts.default) ? acts.default : null;
    const entries = Object.values(acts).filter((v) => isObj(v) && Object.keys(v).length > 0);
    return entries.length === 1 ? entries[0] : null;
  }

  hasDefaultFallbackBinding(actId, btnId) {
    const defObj = this.fallbackActivityEntry();
    if (!defObj || defObj === this.remoteMapData?.activities?.[actId]) return false;
    const b = defObj[btnId];
    return Boolean(b && typeof b === 'object' && !Array.isArray(b) && Object.keys(b).length > 0 && b.type !== 'none' && b.action !== 'none');
  }

  resolveActivityBinding(actId, btnId) {
    const acts = this.remoteMapData?.activities;
    const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
    if (!isObj(acts)) return { source: 'none', mapping: null };
    if (String(actId) !== '-1') {
      const ownEntry = acts[actId];
      if (isObj(ownEntry) && Object.prototype.hasOwnProperty.call(ownEntry, btnId)) {
        const own = ownEntry[btnId];
        if (!isObj(own)) return { source: 'none', mapping: null };
        return { source: 'here', mapping: own };
      }
    }
    const defObj = this.fallbackActivityEntry();
    const def = defObj?.[btnId];
    if (isObj(def)) {
      const src = (String(actId) === '-1' && isObj(acts['-1'])) ? 'here' : 'default';
      return { source: src, mapping: def };
    }
    return { source: 'none', mapping: null };
  }

  selectRemoteButton(btnId, openModal = false) {
    const isPhysNav = Boolean(this.remoteConfig?.physicalNavEnabled || this.remoteConfig?.physical_nav === 1 || this.remoteConfig?.physical_nav === true);
    const physNavKeys = new Set(['Ha1', 'Ha2', 'Ha3', 'Ha4', 'RockerUp', 'RockerDown']);
    const isReserved = isPhysNav && physNavKeys.has(btnId);

    if (isReserved && openModal) {
      showToast(tf('btn_reserved_physical_nav', { button: btnId }), 'warning');
      return;
    }

    this._remoteScreenBtnTarget = null;
    this.remoteSelectedBtn = btnId;
    document.querySelectorAll('.remote-hotspot').forEach(b => {
      b.classList.toggle('selected', b.getAttribute('data-btn') === btnId);
    });
    const lbl = document.getElementById('remoteSelectedBtnLabel');
    if (lbl) lbl.textContent = btnId;

    const actSel = document.getElementById('remoteActivitySelect');
    if (actSel && this.remoteSelectedActivityId && actSel.value !== this.remoteSelectedActivityId) {
      actSel.value = this.remoteSelectedActivityId;
    }
    const actId = this.remoteSelectedActivityId || actSel?.value || '-1';
    const actName = actSel ? actSel.options[actSel.selectedIndex]?.text || t('off_idle') : t('off_idle');
    const modalActLbl = document.getElementById('remoteModalActivityName');
    if (modalActLbl) modalActLbl.textContent = actName;

    let mapping = null;
    let bindingSource = 'none';
    if (this.remoteContextMode === 'device') {
      const devSel = document.getElementById('remoteDeviceSelect');
      const devId = this.remoteSelectedDeviceId || devSel?.value || (this.inventory.devices?.[0]?.id);
      const devName = devSel ? devSel.options[devSel.selectedIndex]?.text || devId : devId;
      if (modalActLbl) modalActLbl.textContent = tf('device_with_name', { name: devName });
      mapping = this.remoteMapData?.devices?.[devId]?.[btnId];
      bindingSource = mapping ? 'here' : 'none';
    } else if (this.remoteContextMode === 'layer') {
      const layerName = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value || '';
      if (modalActLbl) modalActLbl.textContent = layerName ? tf('layer_with_name', { name: layerName }) : t('layer_none_selected');
      mapping = layerName ? this.remoteMapData?.layers?.[layerName]?.[btnId] : null;
      bindingSource = mapping ? 'here' : 'none';
    } else {
      if (modalActLbl) modalActLbl.textContent = actName;
      const resolved = this.resolveActivityBinding(actId, btnId);
      mapping = resolved.mapping;
      bindingSource = resolved.source;
    }

    const shortTab = document.querySelector('.remote-stage-tab[data-stage="short"]');
    if (shortTab) shortTab.style.display = '';
    this._remoteBtnDraft = (mapping && typeof mapping === 'object') ? JSON.parse(JSON.stringify(mapping)) : {};
    this._remoteBtnStage = 'short';
    this._renderRemoteBtnStageForm(this._remoteBtnDraft);

    const stat = document.getElementById('remoteSelectedBtnStatus');
    if (stat) {
      if (isReserved) {
        stat.className = 'badge warning';
        stat.textContent = t('badge_reserved_physical_nav');
      } else {
        const isMapped = Boolean(mapping && mapping.type !== 'none' && mapping.action !== 'none' &&
          (mapping.action || mapping.type || mapping.command || mapping.activityId || mapping.longPress || mapping.doublePress));
        if (isMapped && bindingSource === 'default') {
          stat.className = 'badge subtle';
          stat.textContent = t('hub_default');
        } else {
          stat.className = `badge ${isMapped ? 'ok' : 'subtle'}`;
          stat.textContent = isMapped ? t('badge_mapped') : t('unmapped');
        }
      }
    }

    if (openModal && !isReserved) {
      if (this.remoteContextMode === 'layer' && !(this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value)) {
        showToast(t('layer_create_first'), 'warning');
        return;
      }
      const m = document.getElementById('remoteBtnModal');
      if (m) m.style.display = 'flex';
    }
  }

  openScreenButtonExtraModal(item, onSave) {
    if (!item || typeof item !== 'object') return;
    this._remoteScreenBtnTarget = { item, onSave };
    const lbl = document.getElementById('remoteSelectedBtnLabel');
    if (lbl) lbl.textContent = item.label || item.command || t('screen_button_lbl');
    const modalActLbl = document.getElementById('remoteModalActivityName');
    const actSel = document.getElementById('remoteActivitySelect');
    if (modalActLbl) modalActLbl.textContent = actSel ? actSel.options[actSel.selectedIndex]?.text || t('off_idle') : t('off_idle');
    const stat = document.getElementById('remoteSelectedBtnStatus');
    const hasExtra = Boolean(item.longPress || item.doublePress);
    if (stat) {
      stat.className = `badge ${hasExtra ? 'ok' : 'subtle'}`;
      stat.textContent = hasExtra ? t('badge_mapped') : t('unmapped');
    }
    const shortTab = document.querySelector('.remote-stage-tab[data-stage="short"]');
    if (shortTab) shortTab.style.display = 'none';
    this._remoteBtnDraft = {
      ...(item.longPress ? { longPress: JSON.parse(JSON.stringify(item.longPress)) } : {}),
      ...(item.doublePress ? { doublePress: JSON.parse(JSON.stringify(item.doublePress)) } : {}),
      ...(item.longPressMs ? { longPressMs: item.longPressMs } : {}),
      ...(item.doublePressMs ? { doublePressMs: item.doublePressMs } : {})
    };
    this._remoteBtnStage = 'longPress';
    this._renderRemoteBtnStageForm(this._remoteBtnDraft);
    const m = document.getElementById('remoteBtnModal');
    if (m) m.style.display = 'flex';
  }

  _remoteBtnStageTarget(draft, stage) {
    if (!draft || typeof draft !== 'object') return null;
    if (stage === 'longPress') return draft.longPress || null;
    if (stage === 'doublePress') return draft.doublePress || null;
    if (!draft.action && !draft.type && !draft.command && !draft.activityId && !draft.script && draft.type !== 'none') {
      return null;
    }
    return draft;
  }

  _buildRemoteActionObjFromForm() {
    const type = document.getElementById('remoteActionType')?.value;
    let mapObj = null;
    // the stage's binding before the edit: a fixed value (12.4) it had stays with the same command
    const prev = this._remoteBtnStageTarget(this._remoteBtnDraft, this._remoteBtnStage || 'short');
    if (type === 'command') {
      const cmdSel = document.getElementById('remoteTargetCommand');
      const selOpt = cmdSel?.selectedOptions?.[0] || cmdSel?.options?.[cmdSel?.selectedIndex];
      const cmdId = selOpt?.dataset?.cmdId || '';
      const tr = selOpt?.dataset?.tr || '';
      const plug = selOpt?.dataset?.plug || '';
      mapObj = {
        type: 'command',
        action: 'device_cmd',
        deviceId: document.getElementById('remoteTargetDevice')?.value,
        command: cmdSel?.value,
        ...(cmdId ? { commandId: cmdId } : {}),
        ...(tr ? { transport: tr } : {}),
        ...(plug ? { plugin: plug } : {})
      };
      Object.assign(mapObj, keptValue(prev, mapObj.deviceId, mapObj.command));
    } else if (type === 'activity_start') {
      mapObj = {
        type: 'activity_start',
        action: 'activity_start',
        activityId: document.getElementById('remoteTargetActivity')?.value
      };
    } else if (type === 'activity_stop') {
      mapObj = { type: 'activity_stop', action: 'activity_stop' };
    } else if (type === 'help') {
      mapObj = { type: 'help', action: 'help' };
    } else if (type === 'sleep_timer') {
      mapObj = this.sleepTimerBinding(document.getElementById('remoteSleepMinutes')?.value || 'menu');
    } else if (type === 'layer_toggle') {
      const layer = document.getElementById('remoteTargetLayer')?.value || '';
      mapObj = { type: 'layer_toggle', action: 'layer_toggle' };
      if (layer) mapObj.layer = layer;
      const onDev = document.getElementById('remoteLayerOnDevice')?.value;
      const onCmd = document.getElementById('remoteLayerOnCommand')?.value;
      if (onDev && onCmd) mapObj.on = { deviceId: onDev, command: onCmd, ...keptValue(prev?.on, onDev, onCmd) };
      const offDev = document.getElementById('remoteLayerOffDevice')?.value;
      const offCmd = document.getElementById('remoteLayerOffCommand')?.value;
      if (offDev && offCmd) mapObj.off = { deviceId: offDev, command: offCmd, ...keptValue(prev?.off, offDev, offCmd) };
    } else if (type === 'script') {
      mapObj = {
        type: 'script',
        action: 'script',
        script: document.getElementById('remoteTargetScript')?.value
      };
    }
    return { type, mapObj };
  }

  _stashRemoteBtnStageForm() {
    if (!this._remoteBtnDraft) this._remoteBtnDraft = {};
    const stage = this._remoteBtnStage || 'short';
    const { type, mapObj } = this._buildRemoteActionObjFromForm();

    if (stage === 'short') {
      const lp = this._remoteBtnDraft.longPress;
      const dp = this._remoteBtnDraft.doublePress;
      const lpMs = this._remoteBtnDraft.longPressMs;
      const dpMs = this._remoteBtnDraft.doublePressMs;
      this._remoteBtnDraft = (type !== 'none' && mapObj) ? { ...mapObj } : {};
      if (mapObj && !this.remoteIsScreenless && document.getElementById('remoteBtnConfirmChk')?.checked) {
        this._remoteBtnDraft.confirm = true;
      }
      if (lp) this._remoteBtnDraft.longPress = lp;
      if (dp) this._remoteBtnDraft.doublePress = dp;
      if (lpMs) this._remoteBtnDraft.longPressMs = lpMs;
      if (dpMs) this._remoteBtnDraft.doublePressMs = dpMs;
    } else if (stage === 'longPress') {
      if (type !== 'none' && mapObj) this._remoteBtnDraft.longPress = mapObj;
      else delete this._remoteBtnDraft.longPress;
    } else if (stage === 'doublePress') {
      if (type !== 'none' && mapObj) this._remoteBtnDraft.doublePress = mapObj;
      else delete this._remoteBtnDraft.doublePress;
    }
    const lpIn = Number(document.getElementById('remoteBtnLongMs')?.value || 0);
    const dpIn = Number(document.getElementById('remoteBtnDoubleMs')?.value || 0);
    if (lpIn >= 200 && lpIn <= 2000) this._remoteBtnDraft.longPressMs = lpIn;
    else delete this._remoteBtnDraft.longPressMs;
    if (dpIn >= 150 && dpIn <= 800) this._remoteBtnDraft.doublePressMs = dpIn;
    else delete this._remoteBtnDraft.doublePressMs;
  }

  switchRemoteBtnStage(nextStage) {
    if (this._remoteScreenBtnTarget && nextStage === 'short') return;
    this._stashRemoteBtnStageForm();
    this._remoteBtnStage = nextStage;
    this._renderRemoteBtnStageForm(this._remoteBtnDraft);
  }

  _renderRemoteBtnStageForm(draft) {
    const stage = this._remoteBtnStage || 'short';
    document.querySelectorAll('.remote-stage-tab').forEach(btn => {
      btn.classList.toggle('active', btn.getAttribute('data-stage') === stage);
    });
    const timingRow = document.getElementById('remoteBtnTimingRow');
    if (timingRow) timingRow.style.display = stage === 'short' ? 'none' : 'flex';
    const lpEl = document.getElementById('remoteBtnLongMs');
    const dpEl = document.getElementById('remoteBtnDoubleMs');
    if (lpEl) lpEl.value = draft?.longPressMs ? String(draft.longPressMs) : '';
    if (dpEl) dpEl.value = draft?.doublePressMs ? String(draft.doublePressMs) : '';

    const mapping = this._remoteBtnStageTarget(draft, stage);
    const typeSel = document.getElementById('remoteActionType');
    const devSel = document.getElementById('remoteTargetDevice');
    const isDevScope = !this._remoteScreenBtnTarget && this.remoteContextMode === 'device';
    const isScreenModal = Boolean(this._remoteScreenBtnTarget);
    if (typeSel) {
      if (isDevScope) {
        Array.from(typeSel.options).forEach(opt => {
          const ok = opt.value === 'command' || opt.value === 'none';
          opt.disabled = !ok;
          opt.style.display = ok ? '' : 'none';
        });
      } else if (isScreenModal) {
        Array.from(typeSel.options).forEach(opt => {
          const ok = opt.value === 'none' || opt.value === 'command' || opt.value === 'activity_start' || opt.value === 'activity_stop';
          opt.disabled = !ok;
          opt.style.display = ok ? '' : 'none';
        });
      } else {
        Array.from(typeSel.options).forEach(opt => {
          opt.disabled = false;
          opt.style.display = '';
        });
      }
      if (!mapping) typeSel.value = 'none';
      else if (mapping.type === 'activity_start' || mapping.action === 'activity_start') typeSel.value = 'activity_start';
      else if (mapping.type === 'activity_stop' || mapping.action === 'activity_stop' || mapping.action === 'poweroff') typeSel.value = 'activity_stop';
      else if (mapping.action === 'sleep_timer') typeSel.value = 'sleep_timer';
      else if (mapping.action === 'layer_toggle' || mapping.type === 'layer_toggle') typeSel.value = 'layer_toggle';
      else if (mapping.type === 'sequence') typeSel.value = 'none';
      else if (mapping.type) typeSel.value = mapping.type;
      else if (mapping.action === 'device_cmd' || mapping.command) typeSel.value = 'command';
      else typeSel.value = 'none';
      this.toggleRemoteActionFields();
    }

    if (devSel) {
      if (isDevScope) {
        const curDev = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value;
        if (curDev) devSel.value = curDev;
        devSel.disabled = true;
      } else {
        devSel.disabled = false;
        if (mapping && (mapping.deviceId || mapping.targetDevice)) {
          devSel.value = mapping.deviceId || mapping.targetDevice;
        }
      }
    }

    if (mapping && (mapping.activityId || mapping.targetActivity)) {
      const actTgt = document.getElementById('remoteTargetActivity');
      if (actTgt) actTgt.value = mapping.activityId || mapping.targetActivity;
    }
    this.fillSleepMinutesSelect(document.getElementById('remoteSleepMinutes'),
      mapping && mapping.action === 'sleep_timer' ? mapping.minutes : undefined);
    this._populateLayerFields(mapping);
    if (mapping && mapping.script) {
      const scrField = document.getElementById('remoteTargetScript');
      if (scrField) scrField.value = mapping.script;
    }
    this.updateRemoteCommandDropdown(mapping?.command, mapping?.commandId || '', mapping?.transport || '', mapping?.plugin || '');

    const confirmWrap = document.getElementById('remoteBtnConfirmWrap');
    const confirmChk = document.getElementById('remoteBtnConfirmChk');
    if (confirmWrap) confirmWrap.style.display = (this.remoteIsScreenless || isScreenModal || stage !== 'short') ? 'none' : 'block';
    if (confirmChk) confirmChk.checked = Boolean(draft?.confirm);
  }

  updateRemoteCommandDropdown(curVal, curCmdId = '', curTr = '', curPlug = '') {
    const devId = document.getElementById('remoteTargetDevice')?.value;
    const cmdSel = document.getElementById('remoteTargetCommand');
    if (!cmdSel) return;
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    const cmds = (dev?.commands || []).slice().sort((a, b) => (a.name || '').localeCompare(b.name || '', undefined, { sensitivity: 'base' }));
    const counts = {};
    cmds.forEach(c => { const k = String(c.name || '').toLowerCase(); counts[k] = (counts[k] || 0) + 1; });
    const selIdx = this.bindingCommandIndex(cmds, { command: curVal, commandId: curCmdId, transport: curTr, plugin: curPlug }, dev);
    cmdSel.innerHTML = cmds.map((c, i) => {
      const dup = counts[String(c.name || '').toLowerCase()] > 1;
      const plug = this.bindingCommandPlugin(c, dev);
      const badge = c.transport === 'plugin' && plug ? plug : (c.transport ? c.transport.toUpperCase() : '');
      const label = (dup && badge) ? `${c.name} [${badge}]` : c.name;
      const sel = i === selIdx;
      return `<option value="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plug="${escapeHtml(plug)}" ${sel ? 'selected' : ''}>${escapeHtml(label)}</option>`;
    }).join('');
  }

  toggleRemoteActionFields() {
    const t = document.getElementById('remoteActionType')?.value;
    const wCmd = document.getElementById('remoteCommandFields');
    const wAct = document.getElementById('remoteActivityFields');
    const wScr = document.getElementById('remoteScriptFields');

    if (wCmd) wCmd.style.display = t === 'command' ? 'block' : 'none';
    if (wAct) wAct.style.display = t === 'activity_start' ? 'block' : 'none';
    if (wScr) wScr.style.display = t === 'script' ? 'block' : 'none';
    const wSleep = document.getElementById('remoteSleepFields');
    if (wSleep) wSleep.style.display = t === 'sleep_timer' ? 'block' : 'none';
    const wLayer = document.getElementById('remoteLayerFields');
    if (wLayer) wLayer.style.display = t === 'layer_toggle' ? 'flex' : 'none';
  }

  _populateLayerFields(mapping) {
    const tgtSel = document.getElementById('remoteTargetLayer');
    const layers = Object.keys(this.remoteMapData?.layers || {});
    if (tgtSel) {
      tgtSel.innerHTML = `<option value="">${escapeHtml(t('layer_default_act_opt'))}</option>` +
        layers.map(n => `<option value="${escapeHtml(n)}">${escapeHtml(n)}</option>`).join('');
      tgtSel.value = (mapping?.layer && layers.includes(mapping.layer)) ? mapping.layer : '';
    }
    const devs = this.inventory.devices || [];
    for (const [which, sub] of [['On', mapping?.on], ['Off', mapping?.off]]) {
      const dEl = document.getElementById(`remoteLayer${which}Device`);
      if (dEl) {
        dEl.innerHTML = `<option value="">${escapeHtml(t('none_unmapped_opt'))}</option>` +
          devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
        dEl.value = sub?.deviceId ? String(sub.deviceId) : '';
      }
      this.updateRemoteLayerCommandDropdown(which, sub?.command || '');
    }
  }

  updateRemoteLayerCommandDropdown(which, curCmd = '') {
    const devId = document.getElementById(`remoteLayer${which}Device`)?.value || '';
    const cmdEl = document.getElementById(`remoteLayer${which}Command`);
    if (!cmdEl) return;
    if (!devId) {
      cmdEl.innerHTML = `<option value="">${escapeHtml(t('none_unmapped_opt'))}</option>`;
      return;
    }
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    const cmds = dev?.commands || [];
    cmdEl.innerHTML = cmds.map(c => `<option value="${escapeHtml(c.name)}" ${c.name === curCmd ? 'selected' : ''}>${escapeHtml(c.name)}</option>`).join('');
  }

  refreshRemoteLayerControls() {
    if (!this.remoteMapData || typeof this.remoteMapData !== 'object') return;
    if (!this.remoteMapData.layers || typeof this.remoteMapData.layers !== 'object') this.remoteMapData.layers = {};
    const names = Object.keys(this.remoteMapData.layers);
    const sel = document.getElementById('remoteLayerSelect');
    if (sel) {
      if (names.length === 0) {
        sel.innerHTML = `<option value="">${escapeHtml(t('layer_none_selected'))}</option>`;
        this.remoteSelectedLayer = '';
      } else {
        sel.innerHTML = names.map(n => `<option value="${escapeHtml(n)}">${escapeHtml(n)}</option>`).join('');
        if (!this.remoteSelectedLayer || !names.includes(this.remoteSelectedLayer)) {
          this.remoteSelectedLayer = names[0];
        }
        sel.value = this.remoteSelectedLayer;
      }
    }
  }

  isValidLayerName(name) {
    return /^[a-zA-Z0-9_-]{1,23}$/.test(name) && !/^\d+$/.test(name);
  }

  createRemoteLayer() {
    const name = (window.prompt(t('layer_name_prompt'), '') || '').trim();
    if (!name) return;
    if (!this.isValidLayerName(name)) {
      return showToast(t('layer_name_invalid'), 'warning');
    }
    if (!this.remoteMapData.layers) this.remoteMapData.layers = {};
    if (!this.remoteMapData.layers[name]) this.remoteMapData.layers[name] = {};
    this.remoteSelectedLayer = name;
    this.refreshRemoteLayerControls();
    this.updateRemoteButtonStates();
    this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
  }

  renameRemoteLayer() {
    const oldName = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value;
    if (!oldName || !this.remoteMapData?.layers?.[oldName]) return;
    const nextName = (window.prompt(t('layer_rename_prompt'), oldName) || '').trim();
    if (!nextName || nextName === oldName) return;
    if (!this.isValidLayerName(nextName)) {
      return showToast(t('layer_name_invalid'), 'warning');
    }
    if (this.remoteMapData.layers[nextName]) return showToast(t('layer_exists_err'), 'warning');
    this.remoteMapData.layers[nextName] = this.remoteMapData.layers[oldName];
    delete this.remoteMapData.layers[oldName];
    this.remoteSelectedLayer = nextName;
    this.refreshRemoteLayerControls();
    this.updateRemoteButtonStates();
  }

  async deleteRemoteLayer() {
    const name = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value;
    if (!name || !this.remoteMapData?.layers?.[name]) return;
    if (!await showConfirm(tf('layer_delete_confirm', { name }), { title: t('layer_delete_btn'), okText: t('delete') })) return;
    delete this.remoteMapData.layers[name];
    this.remoteSelectedLayer = Object.keys(this.remoteMapData.layers)[0] || '';
    this.refreshRemoteLayerControls();
    this.updateRemoteButtonStates();
    this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
  }

  // What a "sleep_timer" binding does (issue #338): 'menu' (no minutes) opens the remote's Sleep
  // Timer screen, the default; minutes start the timer directly, 0 cancels it
  sleepTimerOptions() {
    return ['menu', 15, 30, 45, 60, 90, 120, 180, 240, 0];
  }

  sleepTimerValue(minutes) {
    return minutes === undefined || minutes === null || minutes === '' ? 'menu' : Number(minutes);
  }

  sleepTimerOptionLabel(min) {
    if (min === 'menu') return t('sleep_timer_menu_opt');
    if (min === 0) return t('sleep_timer_cancel_opt');
    return min % 60 === 0 && min >= 60 ? tf('sleep_timer_hours_opt', { n: min / 60 }) : tf('sleep_timer_minutes_opt', { n: min });
  }

  sleepTimerOptionsHtml(minutes) {
    const sel = this.sleepTimerValue(minutes);
    return this.sleepTimerOptions()
      .map(m => `<option value="${m}" ${m === sel ? 'selected' : ''}>${escapeHtml(this.sleepTimerOptionLabel(m))}</option>`)
      .join('');
  }

  fillSleepMinutesSelect(selEl, minutes) {
    if (!selEl) return;
    const want = this.sleepTimerOptions().includes(this.sleepTimerValue(minutes)) ? this.sleepTimerValue(minutes) : 'menu';
    selEl.innerHTML = this.sleepTimerOptionsHtml(want === 'menu' ? undefined : want);
    selEl.value = String(want);
  }

  // A binding from the editor's choice: no "minutes" for the menu
  sleepTimerBinding(value) {
    const b = { type: 'sleep_timer', action: 'sleep_timer' };
    if (value !== 'menu' && value !== undefined && value !== '') b.minutes = parseInt(value, 10) || 0;
    return b;
  }

  applyRemoteMapping() {
    this._stashRemoteBtnStageForm();
    const d = this._remoteBtnDraft || {};
    const hasShort = Boolean(d.action || d.type || d.command || d.activityId || d.script);
    const hasExtra = Boolean(d.longPress || d.doublePress);

    if (this._remoteScreenBtnTarget) {
      const { item, onSave } = this._remoteScreenBtnTarget;
      if (d.longPress) item.longPress = d.longPress; else delete item.longPress;
      if (d.doublePress) item.doublePress = d.doublePress; else delete item.doublePress;
      if (d.longPressMs) item.longPressMs = d.longPressMs; else delete item.longPressMs;
      if (d.doublePressMs) item.doublePressMs = d.doublePressMs; else delete item.doublePressMs;
      this._remoteScreenBtnTarget = null;
      if (onSave) onSave();
      const modal = document.getElementById('remoteBtnModal');
      if (modal) modal.style.display = 'none';
      return;
    }

    if (this.remoteContextMode === 'device') {
      const devId = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value;
      if (devId) {
        if (!this.remoteMapData.devices) this.remoteMapData.devices = {};
        if (!this.remoteMapData.devices[devId]) this.remoteMapData.devices[devId] = {};
        if (!hasShort && !hasExtra) {
          delete this.remoteMapData.devices[devId][this.remoteSelectedBtn];
        } else {
          this.remoteMapData.devices[devId][this.remoteSelectedBtn] = d;
        }
      }
    } else if (this.remoteContextMode === 'layer') {
      const layerName = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value;
      if (layerName) {
        if (!this.remoteMapData.layers) this.remoteMapData.layers = {};
        if (!this.remoteMapData.layers[layerName]) this.remoteMapData.layers[layerName] = {};
        if (!hasShort && !hasExtra) {
          delete this.remoteMapData.layers[layerName][this.remoteSelectedBtn];
        } else {
          this.remoteMapData.layers[layerName][this.remoteSelectedBtn] = d;
        }
      }
    } else {
      const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
      if (!this._persistedFallbackKeys) this.syncPersistedFallbackKeys();
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};

      if (!hasShort && !hasExtra) {
        this.clearActivityKey(actId, this.remoteSelectedBtn);
      } else {
        if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
        this.remoteMapData.activities[actId][this.remoteSelectedBtn] = d;
      }
    }
    this.updateRemoteButtonStates();
    const modal = document.getElementById('remoteBtnModal');
    if (modal) modal.style.display = 'none';
  }

  syncPersistedFallbackKeys() {
    const acts = this.remoteMapData?.activities;
    this._persistedFallbackKeys = new Set(
      ['-1', 'default'].filter((k) => acts && Object.prototype.hasOwnProperty.call(acts, k))
    );
  }

  isPersistedFallbackKey(actId) {
    if (!this._persistedFallbackKeys) this.syncPersistedFallbackKeys();
    return this._persistedFallbackKeys.has(actId);
  }

  promoteFallbackToOff() {
    const acts = this.remoteMapData?.activities;
    if (!acts || Object.prototype.hasOwnProperty.call(acts, '-1')) return;
    const defObj = this.fallbackActivityEntry();
    if (!defObj || typeof defObj !== 'object' || Array.isArray(defObj)) return;
    const offEntry = {};
    for (const [k, v] of Object.entries(defObj)) {
      if (k !== 'screen_buttons') {
        offEntry[k] = typeof structuredClone === 'function' ? structuredClone(v) : JSON.parse(JSON.stringify(v));
      }
    }
    acts['-1'] = offEntry;
    if (!this._persistedFallbackKeys) this.syncPersistedFallbackKeys();
    this._persistedFallbackKeys.add('-1');
    if (defObj === acts.default) {
      delete acts.default;
      this._persistedFallbackKeys.delete('default');
    }
  }

  clearActivityKey(actId, btnId) {
    const acts = this.remoteMapData?.activities;
    if (!acts) return;
    if (!this._persistedFallbackKeys) this.syncPersistedFallbackKeys();
    const wasInherited = this.hasDefaultFallbackBinding(actId, btnId);
    const hadEntry = Object.prototype.hasOwnProperty.call(acts, actId);
    if (hadEntry && acts[actId] && typeof acts[actId] === 'object') {
      const hadKey = Object.prototype.hasOwnProperty.call(acts[actId], btnId);
      delete acts[actId][btnId];
      if (!Object.keys(acts[actId]).length) {
        const keepEmptyFallback = (actId === '-1' || actId === 'default') && this.isPersistedFallbackKey(actId);
        if (!keepEmptyFallback) {
          const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
          const hasExplicitFallback = Object.prototype.hasOwnProperty.call(acts, '-1')
            || Object.prototype.hasOwnProperty.call(acts, 'default');
          const otherNonEmpty = Object.entries(acts).filter(([k, v]) => k !== actId && isObj(v) && Object.keys(v).length > 0);
          if (hadKey && !hasExplicitFallback && otherNonEmpty.length === 1 && !wasInherited && actId !== '-1' && actId !== 'default') {
            acts[actId][btnId] = { type: 'none', action: 'none' };
            return;
          }
          delete acts[actId];
        }
      }
    }
    if (wasInherited) {
      this.promoteFallbackToOff();
      if (String(actId) === '-1') {
        if (!acts['-1']) acts['-1'] = {};
        delete acts['-1'][btnId];
      } else {
        if (!acts[actId]) acts[actId] = {};
        acts[actId][btnId] = { type: 'none', action: 'none' };
      }
    }
  }

  clearRemoteMapping() {
    if (this._remoteScreenBtnTarget) {
      const { item, onSave } = this._remoteScreenBtnTarget;
      delete item.longPress;
      delete item.doublePress;
      delete item.longPressMs;
      delete item.doublePressMs;
      this._remoteScreenBtnTarget = null;
      if (onSave) onSave();
      const modal = document.getElementById('remoteBtnModal');
      if (modal) modal.style.display = 'none';
      return;
    }
    if (this.remoteContextMode === 'device') {
      const devId = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value;
      if (devId && this.remoteMapData.devices?.[devId]) {
        delete this.remoteMapData.devices[devId][this.remoteSelectedBtn];
      }
    } else if (this.remoteContextMode === 'layer') {
      const layerName = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value;
      if (layerName && this.remoteMapData.layers?.[layerName]) {
        delete this.remoteMapData.layers[layerName][this.remoteSelectedBtn];
      }
    } else {
      const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
      this.clearActivityKey(actId, this.remoteSelectedBtn);
    }
    this.selectRemoteButton(this.remoteSelectedBtn, false);
    this.updateRemoteButtonStates();
    const modal = document.getElementById('remoteBtnModal');
    if (modal) modal.style.display = 'none';
  }

  updateEmptyMapNotice() {
    const notice = document.getElementById('rfEmptyMapNotice');
    if (!notice) return;
    const slots = this.rfActiveSlots || [];
    const slot = this.selectedRemoteSlot || 1;
    const show = slots.includes(slot) && slots.some(n => n !== slot) &&
      !this.remoteMapLoadError && emptyMap(this.remoteMapData);
    notice.style.display = show ? 'block' : 'none';
  }

  // The page the remote opens the selected activity on: startPage "numpad" or "favorites", none
  // for its commands. It replaces the numpadFirst of a map saved before startPage.
  setRemoteStartPage(page) {
    const actId = this.remoteSelectedActivityId || '-1';
    if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
    if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
    const act = this.remoteMapData.activities[actId];
    delete act.numpadFirst;
    if (page === 'numpad' || page === 'favorites') act.startPage = page;
    else delete act.startPage;
  }

  updateRemoteButtonStates() {
    this.updateEmptyMapNotice();
    let actMap = {};
    let actId = '-1';
    let numpadShown = false;
    if (this.remoteContextMode === 'device') {
      const devId = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value;
      actMap = this.remoteMapData?.devices?.[devId] || {};
    } else if (this.remoteContextMode === 'layer') {
      const layerName = this.remoteSelectedLayer || document.getElementById('remoteLayerSelect')?.value || '';
      actMap = layerName ? (this.remoteMapData?.layers?.[layerName] || {}) : {};
      numpadShown = !this.remoteIsScreenless && Boolean(layerName);
    } else {
      actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
      actMap = this.remoteMapData?.activities?.[actId] || {};
      // The touch remotes show the number pad while an activity runs: a page of that activity
      numpadShown = !this.remoteIsScreenless && String(actId) !== '-1';
    }
    const numpad = document.getElementById('remoteNumpadPanel');
    if (numpad) numpad.style.display = numpadShown ? '' : 'none';
    const globalNumpadEnabled = !(this.remoteConfig?.numpadEnabled === false || this.remoteConfig?.numpad_enabled === 0);
    const actNumpadDisabled = Boolean(actMap.numpadDisabled);
    const npChk = document.getElementById('remoteActNumpadEnabled');
    if (npChk) {
      npChk.checked = globalNumpadEnabled && !actNumpadDisabled;
      npChk.disabled = !globalNumpadEnabled;
    }
    // startPage: the page the remote opens the activity on (numpadFirst in a map saved before it);
    // an activity's own option, not a layer's
    const startRow = document.getElementById('remoteActStartPageRow');
    if (startRow) startRow.style.display = this.remoteContextMode === 'layer' ? 'none' : '';
    const startSel = document.getElementById('remoteActStartPage');
    if (startSel) {
      const page = typeof actMap.startPage === 'string' ? actMap.startPage : (actMap.numpadFirst === true ? 'numpad' : '');
      startSel.value = page === 'numpad' || page === 'favorites' ? page : 'commands';
    }
    const npDisHint = document.getElementById('remoteNumpadDisabledHint');
    if (npDisHint) npDisHint.style.display = (numpadShown && (!globalNumpadEnabled || actNumpadDisabled)) ? 'block' : 'none';
    const npGrid = numpad?.querySelector('.remote-numpad-grid');
    if (npGrid) npGrid.style.opacity = (!globalNumpadEnabled || actNumpadDisabled) ? '0.4' : '1';
    const npDevSel = document.getElementById('remoteActNumpadDevice');
    if (npDevSel) {
      const devs = this.inventory.devices || [];
      npDevSel.innerHTML = `<option value="">${escapeHtml(t('numpad_device_auto_opt', '-- Per-key mapping --'))}</option>` +
        devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
      npDevSel.value = actMap.numpadDevice ? String(actMap.numpadDevice) : '';
    }
    const favSec = document.getElementById('remoteSectionFavorites');
    if (favSec) favSec.style.display = numpadShown ? 'block' : 'none';
    if (numpadShown) this.renderRemoteFavorites();
    // The gesture keys: per activity too, as the gesture screen is pulled up from an activity's
    // screen; hidden in Off / Idle, where bindings would act unseen in every activity. A remote whose
    // software has no gesture screen gets a note instead of the keys.
    const gestures = document.getElementById('remoteGesturePanel');
    if (gestures) gestures.style.display = numpadShown ? '' : 'none';
    const gestureGrid = document.getElementById('remoteGestureGrid');
    if (gestureGrid) gestureGrid.style.display = this.remoteGestures === 'no' ? 'none' : '';
    const gestureNote = document.getElementById('remoteGestureUpdateHint');
    if (gestureNote) gestureNote.style.display = this.remoteGestures === 'no' ? '' : 'none';
    // The number keys are mapped per activity: on the touch remotes the pad is a page of the activity
    const numpadPreset = document.getElementById('remoteNumpadPresetRow');
    if (numpadPreset) numpadPreset.style.display = this.remoteNumberKeysEditable() ? '' : 'none';
    const isPhysNav = Boolean(this.remoteConfig?.physicalNavEnabled || this.remoteConfig?.physical_nav === 1 || this.remoteConfig?.physical_nav === true);
    const physNavKeys = new Set(['Ha1', 'Ha2', 'Ha3', 'Ha4', 'RockerUp', 'RockerDown']);

    const isKeyMapped = (id) => {
      if (this.remoteContextMode === 'device' || this.remoteContextMode === 'layer') {
        const b = actMap[id];
        return {
          mapped: Boolean(b && b.type !== 'none' && b.action !== 'none' && (b.action || b.type || b.command || b.activityId || b.longPress || b.doublePress)),
          multi: Boolean(b && (b.longPress || b.doublePress)),
          source: b ? 'here' : 'none'
        };
      }
      const resolved = this.resolveActivityBinding(actId, id);
      const b = resolved.mapping;
      const mapped = Boolean(b && b.type !== 'none' && b.action !== 'none' && (b.action || b.type || b.command || b.activityId || b.longPress || b.doublePress));
      return { mapped, multi: Boolean(b && (b.longPress || b.doublePress)), source: resolved.source };
    };

    document.querySelectorAll('.remote-hotspot').forEach(b => {
      const id = b.getAttribute('data-btn');
      const isReserved = isPhysNav && physNavKeys.has(id);
      const km = isKeyMapped(id);
      b.classList.toggle('mapped', km.mapped);
      b.classList.toggle('has-multi', km.multi);
      b.classList.toggle('has-confirm', Boolean(!this.remoteIsScreenless && actMap[id]?.confirm));
      b.classList.toggle('disabled', isReserved);
      b.classList.toggle('nav-reserved', isReserved);
      if (isReserved) {
        b.setAttribute('title', tf('btn_reserved_physical_nav_title', { button: id }));
        b.setAttribute('aria-disabled', 'true');
      }
    });
    const stat = document.getElementById('remoteSelectedBtnStatus');
    if (stat) {
      if (isPhysNav && physNavKeys.has(this.remoteSelectedBtn)) {
        stat.className = 'badge warning';
        stat.textContent = t('badge_reserved_physical_nav');
      } else {
        const { mapped, source } = isKeyMapped(this.remoteSelectedBtn);
        if (mapped && source === 'default') {
          stat.className = 'badge subtle';
          stat.textContent = t('hub_default');
        } else {
          stat.className = `badge ${mapped ? 'ok' : 'subtle'}`;
          stat.textContent = mapped ? t('badge_mapped') : t('unmapped');
        }
      }
    }
  }

  // Reads the slot's key map. Save All posts the whole map and the Hub replaces its file with it,
  // so after a failed read the editor keeps Save off: an empty map shown here would wipe the slot.
  // Only a reply from the Hub ({"ok":true,"mappings":[]} = no map yet) starts an empty map.
  async loadRemoteMap() {
    const slot = this.selectedRemoteSlot || 1;
    this.remoteMapLoadError = null;
    try {
      const reply = await this.client.getRFMapping(slot);
      if (!reply || typeof reply !== 'object' || Array.isArray(reply)) throw new Error(t('unexpected_reply'));
      const m = { ...reply }; // a copy: the reply object itself is left as the client returned it
      delete m.ok; delete m.mappings; // the Hub's reply when it has no map yet
      if (!m.activities) m.activities = {};
      if (!m.devices) m.devices = {};
      this.remoteMapData = m;
      this.pruneDefaultDeviceScreenButtons();
    } catch (e) {
      console.warn(`Failed to load slot ${slot} mappings:`, e);
      this.remoteMapLoadError = e?.message || String(e);
      this.remoteMapData = { activities: {}, devices: {} };
      showToast(tf('keymap_load_failed_slot', { slot: slot, error: this.remoteMapLoadError }), 'danger');
    }
    this.syncPersistedFallbackKeys();
    const btn = document.getElementById('remoteSaveAllBtn');
    if (btn) btn.disabled = Boolean(this.remoteMapLoadError);
  }

  async saveAllRemoteMappings() {
    const btn = document.getElementById('remoteSaveAllBtn');
    const slot = this.selectedRemoteSlot || 1;
    if (this.remoteMapLoadError) {
      showToast(tf('keymap_not_saved_retry_slot', { error: this.remoteMapLoadError }), 'danger');
      return;
    }
    try {
      if (btn) btn.textContent = t('saving_ellipsis');
      const savedFallbackKeys = new Set(
        ['-1', 'default'].filter((k) => this.remoteMapData?.activities && Object.prototype.hasOwnProperty.call(this.remoteMapData.activities, k))
      );
      // another slot may load (or Clear all run) while the save is in flight: the set belongs
      // to the map that was sent, so it is kept only while that map is still the editor's
      const sentMap = this.remoteMapData;
      await this.client.saveRFMapping(sentMap, slot);
      if (this.remoteMapData === sentMap) this._persistedFallbackKeys = savedFallbackKeys;
      this.updateEmptyMapNotice();
      showToast(t('rf_config_saved'), 'success');
    } catch (err) {
      showToast(t('save_failed') + (err.message || err), 'danger');
    } finally {
      if (btn) btn.textContent = t('save_all_to_hub_btn');
    }
  }

  async clearAllRemoteMappings() {
    const slot = this.selectedRemoteSlot || 1;
    const ok = await showConfirm(
      tf('clear_slot_mappings_confirm', { slot }, `Clear all button mappings of Remote Slot ${slot}? The Hub keeps its map until you save.`),
      { title: t('clear_remote_mappings', 'Clear Remote Mappings'), okText: t('clear', 'Clear') }
    );
    if (!ok) return;

    // Only the editor's copy: Save All writes it, reloading the slot brings the Hub's map back
    this.remoteMapData = { activities: {}, devices: {} };
    this.syncPersistedFallbackKeys();
    this.updateRemoteButtonStates();
    this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
    this.renderRemoteScreenButtons();
    showToast(t('remote_map_cleared', 'Mappings cleared in the editor. Save to write the change to the Hub.'), 'info');
  }

  async pushRemoteConfiguration() {
    const btn = document.getElementById('remotePushRemoteBtn');
    try {
      if (btn) btn.textContent = t('pushing_ellipsis');
      const res = await this.client.pushRfConfig();
      if (res && res.status === 'push_started') {
        showToast(t('config_push_started', 'Configuration push started over RF to Harmony remote!'), 'success');
      } else {
        showToast(t('config_push_success', 'Configuration push triggered successfully.'), 'success');
      }
    } catch (err) {
      showToast((t('push_failed', 'Push failed: ')) + (err.message || err), 'danger');
    } finally {
      if (btn) btn.textContent = t('push_to_remote', 'Push to Remote');
    }
  }

  // Navigation, volume and transport keys from the device picked under Presets & Auto-Mapping
  autoMapRemotePreset() {
    const presetSel = document.getElementById('remotePresetDevice');
    // In device scope the keys go to the edited device's map, and hub_rf sends them to that
    // device: take its commands, not those of another preset device
    const scopeDevId = this.remoteContextMode === 'device'
      ? (this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value) : '';
    if (scopeDevId && presetSel) presetSel.value = String(scopeDevId);
    this.applyRemoteAutoMap(scopeDevId ? String(scopeDevId) : presetSel?.value, STANDARD_KEY_ALIASES);
  }

  // The number keys (the Companion's, the touch remotes' number pad) from the device picked for
  // them: the activity's map only, as the number pad is a page of the running activity
  autoMapRemoteNumbers() {
    if (!this.remoteNumberKeysEditable()) return;
    this.applyRemoteAutoMap(document.getElementById('remoteNumpadPresetDevice')?.value, NUMBER_KEY_ALIASES);
  }

  // Where the number keys can be bound: an activity's map, and on a touch remote only a running
  // activity's (its pad is hidden in Off / Idle, where bindings would act unseen in every activity)
  remoteNumberKeysEditable() {
    if (this.remoteContextMode === 'device') return false;
    const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
    return Boolean(this.remoteIsScreenless) || String(actId) !== '-1';
  }

  // Binds each key of aliases to the first of its alias commands devId has
  applyRemoteAutoMap(devId, aliases) {
    const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
    if (!devId) return alert(t('select_target_dev_first', 'Select target device first.'));
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    if (!dev || !dev.commands) return alert(t('dev_has_no_cmds', 'Device has no commands.'));

    const norm = normKeyName;

    // The map the editor shows: the device's own one in device scope, else the activity's
    const scope = this.remoteContextMode === 'device' ? 'devices' : 'activities';
    const key = scope === 'devices' ? String(devId) : actId;
    if (!this.remoteMapData[scope]) this.remoteMapData[scope] = {};
    if (!this.remoteMapData[scope][key]) this.remoteMapData[scope][key] = {};
    const target = this.remoteMapData[scope][key];

    let mapped = 0;
    Object.entries(aliases).forEach(([btn, list]) => {
      for (const a of list) {
        const cmd = dev.commands.find(c => norm(c.name) === norm(a));
        if (cmd) {
          target[btn] = { type: 'command', action: 'device_cmd', deviceId: devId, command: cmd.name,
            ...keptValue(target[btn], devId, cmd.name) };
          mapped++;
          Object.assign(target[btn], this.commandSlot(cmd, dev));
          break;
        }
      }
    });

    this.updateRemoteButtonStates();
    this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
    showToast(tf('auto_mapped_remote', { count: mapped }), mapped ? 'success' : 'warning');
  }

  /* A screen button leaving the Sleep Timer target: the label and icon that target filled in go
   * with it (ones the user typed or picked stay) */
  dropSleepTimerDefaults(btn) {
    if (btn.label === t('map_action_sleep_timer')) delete btn.label;
    if (btn.icon === 'footermenu_sleeptimer.png') delete btn.icon;
    return btn;
  }

  pruneDefaultDeviceScreenButtons() {
    const devs = this.inventory?.devices;
    const mapDevs = this.remoteMapData?.devices;
    if (!Array.isArray(devs) || !mapDevs || typeof mapDevs !== 'object') return;
    for (const [devId, devObj] of Object.entries(mapDevs)) {
      if (!devObj || typeof devObj !== 'object' || !Array.isArray(devObj.screen_buttons)) continue;
      const curDev = devs.find(d => String(d.id) === String(devId));
      const cmds = curDev?.commands;
      if (!Array.isArray(cmds) || cmds.length === 0 || devObj.screen_buttons.length !== cmds.length) continue;
      const isExactCopy = devObj.screen_buttons.every((b, i) => {
        const cName = cmds[i]?.name || '';
        return b && typeof b === 'object'
          && !b.action && !b.icon
          && (!b.width || b.width === '100%')
          && !b.iconOnly && !b.icon_only && !b.confirm
          && ['commandId', 'transport', 'plugin'].every(k => !b[k] || b[k] === this.commandSlot(cmds[i], curDev)[k])
          && (!b.deviceId || String(b.deviceId) === String(devId))
          && b.command === cName && (b.label || '') === cName;
      });
      if (isExactCopy) {
        delete devObj.screen_buttons;
        if (Object.keys(devObj).length === 0) delete mapDevs[devId];
      }
    }
  }

  renderRemoteScreenButtons() {
    const sbtnsList = document.getElementById('remoteScreenButtonsList');
    const preview = document.getElementById('remoteScreenPreview');
    const devs = this.inventory.devices || [];
    const isDevScope = (this.remoteContextMode === 'device');

    const titleEl = document.getElementById('remoteScreenSectionTitle');
    const helpEl = document.getElementById('remoteScreenSectionHelp');
    if (titleEl) {
      titleEl.textContent = isDevScope ? t('screen_btns_title_device') : t('screen_btns_title_activity');
    }
    if (helpEl) {
      helpEl.textContent = isDevScope
        ? t('screen_btns_help_device')
        : t('touchscreen_devices_btn_desc');
    }

    let sbtns = [];
    let curDev = null;
    let curDevId = null;
    let isDevCustom = false;

    if (isDevScope) {
      const devSel = document.getElementById('remoteDeviceSelect');
      curDevId = this.remoteSelectedDeviceId || devSel?.value || (devs[0]?.id);
      curDev = devs.find(d => String(d.id) === String(curDevId)) || devs[0];
      const devObj = this.remoteMapData.devices?.[curDevId];
      isDevCustom = Array.isArray(devObj?.screen_buttons);
      if (isDevCustom) {
        sbtns = devObj.screen_buttons;
      } else if (curDev && Array.isArray(curDev.commands) && curDev.commands.length > 0) {
        sbtns = curDev.commands.map(c => ({
          label: c.name || '',
          deviceId: String(curDevId),
          command: c.name,
          ...this.commandSlot(c, curDev),
          icon: ''
        }));
      }
    } else {
      const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
      const actObj = this.remoteMapData.activities?.[actId];
      sbtns = Array.isArray(actObj?.screen_buttons) ? actObj.screen_buttons : [];
    }

    const ensureWritableScreenButtons = () => {
      if (!isDevScope) return sbtns;
      if (!this.remoteMapData.devices) this.remoteMapData.devices = {};
      if (!this.remoteMapData.devices[curDevId]) this.remoteMapData.devices[curDevId] = {};
      const devObj = this.remoteMapData.devices[curDevId];
      if (!Array.isArray(devObj.screen_buttons)) {
        devObj.screen_buttons = sbtns.map(b => ({ ...b }));
        sbtns = devObj.screen_buttons;
        const wrap = document.getElementById('resetDeviceScreenButtonsWrap');
        if (wrap) wrap.style.display = 'flex';
      }
      return sbtns;
    };

    // Update screen preview inside the vector remote visual
    if (preview) {
      const fontCls = this.remoteConfig?.fontSize === 'xlarge' ? 'font-xlarge'
        : (this.remoteConfig?.fontSize === 'large' ? 'font-large' : '');
      preview.className = `remote-screen-preview${fontCls ? ' ' + fontCls : ''}`;
      if (sbtns.length === 0) {
        preview.innerHTML = `
          <div style="display:flex;flex-direction:column;align-items:center;justify-content:center;width:100%;min-height:90px;color:#64748b;font-size:8px;text-align:center;padding:12px 4px;gap:4px;">
            <span style="font-size:12px;opacity:0.6;">📱</span>
            <span>${t('no_screen_buttons')}</span>
            <span style="font-size:7px;opacity:0.7;">${t('add_buttons_below')}</span>
          </div>
        `;
      } else {
        preview.innerHTML = sbtns.slice(0, 12).map((b, idx) => {
          const text = b.label || 'Btn ' + (idx + 1);  // i18n-ok: the default label the Hub stores
          const w = String(b.width || '100');
          const wCls = w === '50' ? 'w-50' : (w === '33' ? 'w-33' : 'w-100');
          const hideLbl = Boolean(b.iconOnly && b.icon);
          const cfmCls = b.confirm ? ' is-confirm' : '';
          return `
            <div class="remote-screen-tile ${wCls}${cfmCls}" title="${escapeHtml(text)}" style="display:flex;align-items:center;justify-content:center;gap:3px;overflow:hidden;padding:3px 4px;">
              ${getScreenBtnIconSvg(b.icon, b.label, w === '33' ? 10 : 11)}
              ${hideLbl ? '' : `<span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">${escapeHtml(text)}</span>`}
            </div>
          `;
        }).join('');
      }
    }

    this.updateRemoteScreenCanvas();

    if (!sbtnsList) return;
    const resetHtml = isDevScope
      ? `<div id="resetDeviceScreenButtonsWrap" style="display:${isDevCustom ? 'flex' : 'none'};justify-content:flex-end;margin-bottom:8px;">
           <button type="button" id="resetDeviceScreenButtonsBtn" class="btn btn-xs btn-secondary">${escapeHtml(t('screen_btns_use_device_cmds'))}</button>
         </div>`
      : '';

    this._renderBtnEditorList({
      containerEl: sbtnsList,
      list: sbtns,
      listType: 'screen',
      isDevScope,
      curDev,
      devs,
      prefixHtml: resetHtml,
      ensureWritableList: ensureWritableScreenButtons,
      onChange: () => this.renderRemoteScreenButtons(),
      onLabelInput: () => {
        this.renderRemoteScreenButtons();
      },
      emptyMsg: isDevScope ? t('screen_btns_none_device') : t('screen_btns_none_activity'),
      placeholder: t('screen_btn_label_ph')
    });

    document.getElementById('resetDeviceScreenButtonsBtn')?.addEventListener('click', () => {
      if (this.remoteMapData.devices?.[curDevId]) {
        delete this.remoteMapData.devices[curDevId].screen_buttons;
        if (Object.keys(this.remoteMapData.devices[curDevId]).length === 0) {
          delete this.remoteMapData.devices[curDevId];
        }
      }
      this.renderRemoteScreenButtons();
    });
  }

  /* Renders & wires either screen_buttons or favorites editor lists without duplicating row logic */
  _renderBtnEditorList({ containerEl, list, listType, isDevScope, curDev, devs, prefixHtml = '', ensureWritableList = null, onChange, onLabelInput, emptyMsg, placeholder }) {
    if (!containerEl) return;
    if (list.length === 0) {
      containerEl.innerHTML = `${prefixHtml}<div class="subtle" style="font-size: 13px; padding: 8px 0;">${escapeHtml(emptyMsg)}</div>`;
      return;
    }

    const getWritable = ensureWritableList || (() => list);
    const showWidth = listType === 'screen' && !isDevScope;
    const showExtra = !this.remoteIsScreenless;
    containerEl.innerHTML = prefixHtml + list.map((btn, idx) => {
      const isSleep = !isDevScope && btn.action === 'sleep_timer';
      const sleepOpt = isDevScope ? ''
        : `<option value="${SLEEP_TIMER_TARGET}" ${isSleep ? 'selected' : ''}>${escapeHtml(t('sleep_timer_dev_opt'))}</option>`;
      const devOpts = isDevScope
        ? `<option value="${escapeHtml(curDev?.id)}">${escapeHtml(curDev?.name || curDev?.id)}</option>`
        : devs.map(d => `<option value="${escapeHtml(d.id)}" ${!isSleep && String(d.id) === String(btn.deviceId) ? 'selected' : ''}>${escapeHtml(d.name || d.id)}</option>`).join('') + sleepOpt;
      const targetDev = isDevScope ? curDev : (devs.find(d => String(d.id) === String(btn.deviceId)) || devs[0]);
      const cmds = targetDev?.commands || [];
      const cmdCounts = {};
      cmds.forEach(c => { const k = String(c.name || '').toLowerCase(); cmdCounts[k] = (cmdCounts[k] || 0) + 1; });
      const selIdx = this.bindingCommandIndex(cmds, btn, targetDev);
      const cmdOpts = isSleep
        ? this.sleepTimerOptionsHtml(btn.minutes)
        : cmds.map((c, i) => {
            const dup = cmdCounts[String(c.name || '').toLowerCase()] > 1;
            const plug = this.bindingCommandPlugin(c, targetDev);
            const badge = c.transport === 'plugin' && plug ? plug : (c.transport ? c.transport.toUpperCase() : '');
            const label = (dup && badge) ? `${c.name} [${badge}]` : c.name;
            const sel = i === selIdx;
            return `<option value="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plug="${escapeHtml(plug)}" ${sel ? 'selected' : ''}>${escapeHtml(label)}</option>`;
          }).join('');
      const iconUrl = btn.icon ? getStockIconUrl(btn.icon) : '';
      const iconDispName = btn.icon ? this.formatIconDisplayName(btn.icon) : t('pick_icon');
      const shouldInvert = isDarkMonochromeIcon(btn.icon);
      const wVal = String(btn.width || '100');

      return `
        <div class="screen-btn-row" data-idx="${idx}">
          <span class="screen-btn-num">${idx + 1}</span>
          <div style="display: flex; gap: 2px;">
            <button type="button" class="btn btn-xs btn-ghost screen-btn-up" title="${escapeHtml(t('move_up'))}" ${idx === 0 ? 'disabled style="opacity:0.3;cursor:default;"' : ''}>▲</button>
            <button type="button" class="btn btn-xs btn-ghost screen-btn-down" title="${escapeHtml(t('move_down'))}" ${idx === list.length - 1 ? 'disabled style="opacity:0.3;cursor:default;"' : ''}>▼</button>
          </div>
          <input type="text" class="form-control screen-btn-label" maxlength="32" value="${escapeHtml(btn.label || '')}" placeholder="${escapeHtml(placeholder)}" style="font-size: 12px; padding: 4px 8px;">
          <button type="button" class="btn btn-xs btn-secondary btn-screen-btn-icon" title="${escapeHtml(t('choose_icon'))}" style="display: inline-flex; align-items: center; gap: 6px; padding: 4px 8px; font-size: 11px; height: 30px; text-align: left; overflow: hidden;">
            ${iconUrl ? `<img src="${iconUrl}" data-icon-key="${escapeHtml(btn.icon)}" class="stock-icon-img ${shouldInvert ? 'invert-white' : ''}" style="width: 16px; height: 16px; flex-shrink: 0;" onload="if(window.__harmonyAutoInvert)window.__harmonyAutoInvert(this)" onerror="this.style.display='none'" />` : '<span style="opacity: 0.6; font-size: 13px;">🖼</span>'}
            <span class="screen-btn-icon-text" style="overflow: hidden; text-overflow: ellipsis; white-space: nowrap; max-width: 95px;">${escapeHtml(iconDispName)}</span>
          </button>
          <select class="form-control screen-btn-dev" style="font-size: 12px; padding: 4px 6px; ${isDevScope ? 'display:none;' : ''}" ${isDevScope ? 'disabled' : ''}>
            ${devOpts}
          </select>
          <select class="form-control screen-btn-cmd" style="font-size: 12px; padding: 4px 6px;">
            ${cmdOpts}
          </select>
          ${showWidth ? `
            <select class="form-control screen-btn-width" title="${escapeHtml(t('btn_width_lbl'))}">
              <option value="100" ${wVal === '100' ? 'selected' : ''}>100%</option>
              <option value="50" ${wVal === '50' ? 'selected' : ''}>50%</option>
              <option value="33" ${wVal === '33' ? 'selected' : ''}>33%</option>
            </select>
          ` : ''}
          ${showExtra ? `
            <div class="screen-btn-opts">
              <label style="display:inline-flex;align-items:center;gap:3px;cursor:pointer;margin:0;">
                <input type="checkbox" class="screen-btn-icon-only" ${btn.iconOnly ? 'checked' : ''}>
                <span>${escapeHtml(t('icon_only_lbl'))}</span>
              </label>
              <label style="display:inline-flex;align-items:center;gap:3px;cursor:pointer;margin:0;">
                <input type="checkbox" class="screen-btn-confirm" ${btn.confirm ? 'checked' : ''}>
                <span>${escapeHtml(t('require_confirm_lbl'))}</span>
              </label>
            </div>
          ` : ''}
          <button type="button" class="btn btn-xs ${btn.longPress || btn.doublePress ? 'btn-primary' : 'btn-ghost'} screen-btn-extra" title="${escapeHtml(t('btn_long_double_title'))}">${escapeHtml(t('btn_long_double_short'))}</button>
          <button type="button" class="btn btn-xs btn-ghost screen-btn-del" title="${escapeHtml(t('remove_btn'))}" style="color: var(--danger); font-size: 14px; padding: 2px 6px;">✕</button>
        </div>
      `;
    }).join('');

    containerEl.querySelectorAll('.screen-btn-row').forEach(row => {
      const idx = parseInt(row.getAttribute('data-idx'), 10);
      const lblIn = row.querySelector('.screen-btn-label');
      const iconBtn = row.querySelector('.btn-screen-btn-icon');
      const devSel = row.querySelector('.screen-btn-dev');
      const cmdSel = row.querySelector('.screen-btn-cmd');
      const wSel = row.querySelector('.screen-btn-width');
      const ioChk = row.querySelector('.screen-btn-icon-only');
      const cfmChk = row.querySelector('.screen-btn-confirm');
      const extraBtn = row.querySelector('.screen-btn-extra');
      const delBtn = row.querySelector('.screen-btn-del');
      const upBtn = row.querySelector('.screen-btn-up');
      const downBtn = row.querySelector('.screen-btn-down');

      lblIn?.addEventListener('input', (e) => {
        const wList = getWritable();
        wList[idx].label = e.target.value.trim();
        this.updateRemoteScreenCanvas();
        if (listType === 'screen') {
          const preview = document.getElementById('remoteScreenPreview');
          const tile = preview?.querySelectorAll('.remote-screen-tile')?.[idx];
          if (tile && idx < 12) {
            const text = list[idx].label || `#${idx + 1}`;
            const hideLbl = Boolean(list[idx].iconOnly && list[idx].icon);
            const ic = getScreenBtnIconSvg(list[idx].icon, list[idx].label, 11);
            tile.innerHTML = `${ic}${hideLbl ? '' : `<span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">${escapeHtml(text)}</span>`}`;
            tile.setAttribute('title', text);
          }
        } else if (onLabelInput) {
          onLabelInput();
        }
      });

      iconBtn?.addEventListener('click', () => {
        this.openIconPicker((selectedIcon) => {
          const wList = getWritable();
          wList[idx].icon = selectedIcon;
          onChange();
        }, list[idx].icon);
      });

      upBtn?.addEventListener('click', () => {
        if (idx > 0) {
          const wList = getWritable();
          const item = wList.splice(idx, 1)[0];
          wList.splice(idx - 1, 0, item);
          onChange();
        }
      });

      downBtn?.addEventListener('click', () => {
        if (idx < list.length - 1) {
          const wList = getWritable();
          const item = wList.splice(idx, 1)[0];
          wList.splice(idx + 1, 0, item);
          onChange();
        }
      });

      wSel?.addEventListener('change', (e) => {
        const wList = getWritable();
        if (e.target.value === '100') delete wList[idx].width;
        else wList[idx].width = e.target.value;
        onChange();
      });

      ioChk?.addEventListener('change', (e) => {
        const wList = getWritable();
        if (e.target.checked) wList[idx].iconOnly = true;
        else delete wList[idx].iconOnly;
        onChange();
      });

      cfmChk?.addEventListener('change', (e) => {
        const wList = getWritable();
        if (e.target.checked) wList[idx].confirm = true;
        else delete wList[idx].confirm;
        onChange();
      });

      devSel?.addEventListener('change', (e) => {
        const wList = getWritable();
        const newDevId = e.target.value;
        if (newDevId === SLEEP_TIMER_TARGET) {
          delete wList[idx].deviceId;
          delete wList[idx].command;
          delete wList[idx].commandId;
          delete wList[idx].transport;
          delete wList[idx].plugin;
          delete wList[idx].minutes;
          wList[idx].action = 'sleep_timer';
          if (!wList[idx].label) wList[idx].label = t('map_action_sleep_timer');
          if (!wList[idx].icon) wList[idx].icon = 'footermenu_sleeptimer.png';
          if (cmdSel) cmdSel.innerHTML = this.sleepTimerOptionsHtml(undefined);
          onChange();
          return;
        }
        const wasSleep = wList[idx].action === 'sleep_timer';
        if (wasSleep) this.dropSleepTimerDefaults(wList[idx]);
        delete wList[idx].action;
        delete wList[idx].minutes;
        if (String(wList[idx].deviceId) !== String(newDevId)) delete wList[idx].value; // the old command's (12.4)
        wList[idx].deviceId = newDevId;
        const d = devs.find(x => String(x.id) === String(newDevId));
        if (cmdSel && d) {
          const dCmds = d.commands || [];
          const dCounts = {};
          dCmds.forEach(c => { const k = String(c.name || '').toLowerCase(); dCounts[k] = (dCounts[k] || 0) + 1; });
          cmdSel.innerHTML = dCmds.map(c => {
            const dup = dCounts[String(c.name || '').toLowerCase()] > 1;
            const plug = this.bindingCommandPlugin(c, d);
            const badge = c.transport === 'plugin' && plug ? plug : (c.transport ? c.transport.toUpperCase() : '');
            const label = (dup && badge) ? `${c.name} [${badge}]` : c.name;
            return `<option value="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plug="${escapeHtml(plug)}">${escapeHtml(label)}</option>`;
          }).join('');
          wList[idx].command = dCmds[0]?.name || '';
          if (dCmds[0]?.id) wList[idx].commandId = dCmds[0].id;
          else delete wList[idx].commandId;
          if (dCmds[0]?.transport) wList[idx].transport = dCmds[0].transport;
          else delete wList[idx].transport;
          const plug0 = this.bindingCommandPlugin(dCmds[0], d);
          if (plug0) wList[idx].plugin = plug0;
          else delete wList[idx].plugin;
        }
        if (wasSleep) onChange();
      });

      cmdSel?.addEventListener('change', (e) => {
        const wList = getWritable();
        if (wList[idx].action === 'sleep_timer') {
          if (e.target.value === 'menu') delete wList[idx].minutes;
          else wList[idx].minutes = parseInt(e.target.value, 10) || 0;
        } else {
          if (wList[idx].command !== e.target.value) delete wList[idx].value; // the old command's (12.4)
          wList[idx].command = e.target.value;
          const selOpt = cmdSel.selectedOptions?.[0] || cmdSel.options?.[cmdSel.selectedIndex];
          if (selOpt?.dataset?.cmdId) wList[idx].commandId = selOpt.dataset.cmdId;
          else delete wList[idx].commandId;
          if (selOpt?.dataset?.tr) wList[idx].transport = selOpt.dataset.tr;
          else delete wList[idx].transport;
          if (selOpt?.dataset?.plug) wList[idx].plugin = selOpt.dataset.plug;
          else delete wList[idx].plugin;
        }
      });

      delBtn?.addEventListener('click', () => {
        getWritable().splice(idx, 1);
        onChange();
      });

      extraBtn?.addEventListener('click', () => {
        const wList = getWritable();
        if (wList[idx]) this.openScreenButtonExtraModal(wList[idx], onChange);
      });
    });
  }

  _renderFavGridPreview(actObj, favs) {
    const gridPrev = document.getElementById('remoteFavGridPreview');
    if (!gridPrev) return;
    gridPrev.style.opacity = actObj.favoritesEnabled ? '1' : '0.45';
    if (favs.length === 0) {
      gridPrev.innerHTML = `<div style="grid-column:1 / -1;text-align:center;font-size:11px;color:#64748b;padding:10px;">${escapeHtml(t('favorites_empty'))}</div>`;
    } else {
      gridPrev.innerHTML = favs.slice(0, 12).map((b, i) => {
        const lbl = b.label || b.command || `#${i + 1}`;
        const hideTxt = (actObj.favoritesIconOnly || b.iconOnly) && b.icon;
        const ic = getScreenBtnIconSvg(b.icon, b.label, hideTxt ? 22 : 16);
        return `<div class="remote-fav-cell${b.confirm ? ' is-confirm' : ''}" title="${escapeHtml(lbl)}">${ic}${hideTxt ? '' : `<span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap;max-width:100%;">${escapeHtml(lbl)}</span>`}</div>`;
      }).join('') + (favs.length > 12 ? `<div style="grid-column:1 / -1;text-align:center;font-size:10px;color:var(--accent);">+${favs.length - 12} (${escapeHtml(t('favorites_scrollable'))})</div>` : '');
    }
  }

  renderRemoteFavorites() {
    const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
    if (String(actId) === '-1' || this.remoteContextMode === 'device') return;
    const actObj = this.remoteMapData?.activities?.[actId] || {};
    const favs = Array.isArray(actObj.favorites) ? actObj.favorites : [];

    const enChk = document.getElementById('remoteFavEnabledChk');
    const ioChk = document.getElementById('remoteFavIconOnlyChk');
    if (enChk) enChk.checked = Boolean(actObj.favoritesEnabled);
    if (ioChk) ioChk.checked = Boolean(actObj.favoritesIconOnly);

    const devs = this.inventory.devices || [];
    this._renderFavGridPreview(actObj, favs);

    this._renderBtnEditorList({
      containerEl: document.getElementById('remoteFavoritesList'),
      list: favs,
      listType: 'favorites',
      isDevScope: false,
      curDev: null,
      devs,
      onChange: () => this.renderRemoteFavorites(),
      onLabelInput: () => this._renderFavGridPreview(actObj, favs),
      emptyMsg: t('favorites_empty'),
      placeholder: t('favorite_label_ph')
    });
  }

  addRemoteFavorite() {
    const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
    if (String(actId) === '-1' || this.remoteContextMode === 'device') return;
    if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
    if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
    const actObj = this.remoteMapData.activities[actId];
    if (!Array.isArray(actObj.favorites)) actObj.favorites = [];
    if (actObj.favorites.length >= 48) return;
    const devs = this.inventory.devices || [];
    const firstDev = devs[0];
    actObj.favoritesEnabled = true;
    actObj.favorites.push({
      label: `Fav ${actObj.favorites.length + 1}`, // i18n-ok: default favorite label
      icon: '',
      deviceId: firstDev ? String(firstDev.id) : '',
      command: firstDev?.commands?.[0]?.name || ''
    });
    this.renderRemoteFavorites();
  }

  // Draws the remote screen with the firmware's renderer from the page's unsaved state. The
  // view follows the editing context until the user picks one in the view bar.
  async updateRemoteScreenCanvas() {
    const canvas = document.getElementById('remoteScreenCanvas');
    const bar = document.getElementById('remoteScreenViewBar');
    if (!canvas || !bar) return;
    // The renderer and its loader come from tools/remote_render/build.sh --wasm public/assets
    let preview;
    let module;
    try {
      // Versioned, because the Hub serves /assets/ as immutable: the loader passes the query on
      // to the module, its WebAssembly and the themes
      preview = await import(/* @vite-ignore */ new URL(`assets/remote_preview.js?v=${__REMOTE_RENDERER_VERSION__}`, document.baseURI).href);
      module = await preview.loadHubRenderer(this.client?.baseUrl);
    } catch (e) {
      return; // no renderer in this build: keep the HTML mock-up
    }
    if (!bar.dataset.bound) {
      bar.dataset.bound = '1';
      bar.addEventListener('click', (e) => {
        const view = e.target.closest('[data-view]')?.dataset.view;
        if (!view) return;
        this.remoteScreenView = view;
        this.updateRemoteScreenCanvas();
      });
    }

    const isDevScope = this.remoteContextMode === 'device';
    const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
    const devs = this.remoteDevices || this.inventory.devices || [];
    const devId = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value;
    const context = isDevScope ? `device:${devId}` : `activity:${actId}`;
    if (context !== this.remoteScreenContext) {
      this.remoteScreenContext = context;
      this.remoteScreenView = isDevScope ? 'devices' : (actId === '-1' ? 'activities' : 'commands');
    }

    let view = this.remoteScreenView;
    let select = 0;
    if (view === 'devices' && isDevScope) {
      const idx = devs.slice(0, 16).findIndex(d => String(d.id) === String(devId));
      if (idx >= 0) { view = 'device'; select = idx; }
    }
    preview.writeRemoteConfig(module, {
      activities: this.activitiesData?.activities || [],
      devices: devs,
      remoteMap: this.remoteMapData || {},
    });
    const now = new Date();
    preview.render(module, canvas, {
      view, select, active: actId === '-1' ? '' : preview.remoteActivityId(actId),
      battery: 100, minutes: now.getHours() * 60 + now.getMinutes(),
    });

    canvas.hidden = false;
    document.getElementById('remoteScreenFrame')?.classList.add('rendered');
    bar.style.display = 'flex';
    bar.querySelectorAll('[data-view]').forEach(b => b.classList.toggle('active', b.dataset.view === this.remoteScreenView));
  }

  addRemoteScreenButton() {
    let sbtns = null;
    let targetDevId = '';
    let firstCmd = '';

    if (this.remoteContextMode === 'device') {
      const devId = this.remoteSelectedDeviceId || document.getElementById('remoteDeviceSelect')?.value || (this.inventory.devices?.[0]?.id);
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
      const existing = this.remoteMapData.devices?.[devId]?.screen_buttons;
      const curLen = Array.isArray(existing) ? existing.length : (dev?.commands?.length || 0);
      if (curLen >= 255) {
        return alert(t("max_screen_buttons"));
      }
      if (!this.remoteMapData.devices) this.remoteMapData.devices = {};
      if (!this.remoteMapData.devices[devId]) this.remoteMapData.devices[devId] = {};
      const devObj = this.remoteMapData.devices[devId];
      if (!Array.isArray(devObj.screen_buttons)) {
        devObj.screen_buttons = (dev?.commands || []).map(c => ({
          label: c.name || '',
          deviceId: String(devId),
          command: c.name,
          ...this.commandSlot(c, dev),
          icon: ''
        }));
      }
      sbtns = devObj.screen_buttons;
      targetDevId = String(devId);
      firstCmd = dev?.commands?.[0]?.name || '';
    } else {
      const actId = this.remoteSelectedActivityId || document.getElementById('remoteActivitySelect')?.value || '-1';
      const existing = this.remoteMapData.activities?.[actId]?.screen_buttons;
      /* the config push carries 255 entries per remote, with room kept for the activity start/stop keys */
      if (Array.isArray(existing) && existing.length >= 240) {
        return alert(t("max_screen_buttons"));
      }
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      const actObj = this.remoteMapData.activities[actId];
      if (!Array.isArray(actObj.screen_buttons)) actObj.screen_buttons = [];
      sbtns = actObj.screen_buttons;
      const devs = this.inventory.devices || [];
      const firstDev = devs[0];
      targetDevId = firstDev ? String(firstDev.id) : '';
      firstCmd = firstDev?.commands?.[0]?.name || '';
    }

    sbtns.push({
      label: `Btn ${sbtns.length + 1}`,  // i18n-ok: default label stored on the Hub
      icon: '',
      deviceId: targetDevId,
      command: firstCmd
    });
    this.renderRemoteScreenButtons();
  }


}
