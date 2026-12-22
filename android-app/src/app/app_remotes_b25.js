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
import { HarmonyAppHarmonySearch } from './app_harmony_search.js';
import { keptValue } from './binding_value.js';
import { b25TemplateById, b25TemplateIdForName, b25TemplateKeyForSlot, DEFAULT_B25_TEMPLATE } from './b25_templates.js';

export class HarmonyAppRemotesB25 extends HarmonyAppHarmonySearch {
  async loadRemotesView() {
    const sel = document.getElementById('b25ActivitySelect');
    if (sel) {
      sel.innerHTML = `<option value="-1">${t('off_idle_default')}</option>` +
        (this.activitiesData.activities || []).map(a => `<option value="${escapeHtml(a.id)}">${escapeHtml(a.name || a.label)}</option>`).join('');
    }
    const tgtDev = document.getElementById('b25TargetDevice');
    const presetDev = document.getElementById('b25PresetBtDevice');
    const devs = this.inventory.devices || [];
    if (tgtDev) tgtDev.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
    if (presetDev) presetDev.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');

    const actSel = document.getElementById('b25TargetActivity');
    if (actSel) {
      actSel.innerHTML = (this.activitiesData.activities || []).map(a => `<option value="${escapeHtml(a.id)}">${escapeHtml(a.name || a.label)}</option>`).join('');
    }

    try {
      const [mRes, stRes] = await Promise.allSettled([
        this.client.getRemoteMappings(),
        this.client.getBtRemotePairStatus()
      ]);
      // Save All posts the whole map and the Hub replaces its file with it: after a failed read
      // (a map too large for the Hub answers 500) Save stays off, the editor's empty map would
      // wipe the remote's
      this.b25MapLoadError = mRes.status === 'fulfilled' ? null : (mRes.reason?.message || String(mRes.reason));
      if (mRes.status === 'fulfilled' && mRes.value) {
        this.b25MapData = mRes.value;
      } else if (this.b25MapLoadError) {
        showToast(tf('failed_to_load_error', { error: this.b25MapLoadError }), 'danger');
      }
      const saveBtn = document.getElementById('b25SaveAllBtn');
      if (saveBtn) saveBtn.disabled = Boolean(this.b25MapLoadError);
      const st = stRes.status === 'fulfilled' ? stRes.value : null;
      this.showB25Template(this.b25MapData?.remote?.template);
      this.updateB25StatusUI(st);

    } catch { }

    this.selectB25Button(this.b25SelectedBtn || 'power', false);
    this.updateB25ButtonStates();

    if (this._b25PollTimer) {
      clearInterval(this._b25PollTimer);
      this._b25PollTimer = null;
    }
    this._b25PollTimer = setInterval(async () => {
      const v = document.getElementById('view-remotes');
      if (!v || !v.classList.contains('active')) {
        clearInterval(this._b25PollTimer);
        this._b25PollTimer = null;
        return;
      }
      try {
        const st = await this.client.getBtRemotePairStatus();
        this.updateB25StatusUI(st);
      } catch { }
    }, 2000);
  }

  updateB25StatusUI(st) {
    const pairedName = document.getElementById('b25PairedName');
    const pairedAddr = document.getElementById('b25PairedAddr');
    const stateText = document.getElementById('b25StateText');
    const badge = document.getElementById('b25StatusBadge');
    const scanBtn = document.getElementById('b25ScanBtn');
    const discList = document.getElementById('b25DiscoveredList');

    const bdaddr = st?.bdaddr || this.b25MapData?.remote?.bdaddr || this.b25MapData?.bdaddr || '';
    // A remote that was scanned as a B21 or B25 picks its template, unless the map names one or the
    // person chose; the page then names the remote by it
    if (!this.b25MapData?.remote?.template && !this.b25TemplateChosen) {
      const scanned = (st?.devices || []).find(d => (d.bdaddr || d.addr) === bdaddr)?.name || st?.name;
      const wanted = b25TemplateIdForName(scanned);
      if (wanted && wanted !== DEFAULT_B25_TEMPLATE) this.applyB25Template(wanted);
      else this.showB25Template(DEFAULT_B25_TEMPLATE);
    }
    const tpl = b25TemplateById(this.b25MapData?.remote?.template);
    const name = st?.name || (tpl && tpl.id !== DEFAULT_B25_TEMPLATE ? tpl.name : this.b25MapData?.remote?.name) || 'Homatics B25';
    const isConn = Boolean(st?.connected || (bdaddr && st?.running && (st?.state === 'ready' || st?.state === 'connected')));
    const isScanning = Boolean(st?.scanning);

    if (pairedName) pairedName.textContent = name;
    if (pairedAddr) pairedAddr.textContent = bdaddr || t('val_none');
    const unpairBtn = document.getElementById('b25UnpairBtn');
    // hub_btstack not running cannot forget the remote: it would be pinned again at its next start
    this.b25BtStopped = st?.running === false;
    if (unpairBtn) {
      unpairBtn.style.display = bdaddr ? '' : 'none';
      unpairBtn.disabled = this.b25BtStopped;
    }

    if (isScanning) {
      if (stateText) stateText.textContent = t('b25_scanning_ble');
      if (badge) {
        badge.className = 'badge warn';
        badge.textContent = t('badge_scanning');
      }
    } else {
      if (stateText) stateText.textContent = st?.state || (isConn ? t('b25_state_connected_ready') : (bdaddr ? t('b25_state_paired_offline') : t('idle')));
      if (badge) {
        badge.className = `badge ${isConn ? 'ok' : (bdaddr ? 'warn' : '')}`;
        badge.textContent = isConn ? t('badge_connected') : (bdaddr ? t('badge_paired') : t('badge_offline'));
      }
    }

    if (scanBtn) {
      if (isScanning) {
        scanBtn.textContent = t('stop_scanning');
        scanBtn.classList.remove('btn-primary');
        scanBtn.classList.add('btn-warning');
        scanBtn.setAttribute('data-scanning', 'true');
      } else {
        scanBtn.textContent = t('scan_ble_remotes');
        scanBtn.classList.remove('btn-warning');
        scanBtn.classList.add('btn-primary');
        scanBtn.removeAttribute('data-scanning');
      }
    }

    if (discList && Array.isArray(st?.devices)) {
      const curVal = discList.value;
      if (st.devices.length === 0) {
        if (!isScanning && discList.options.length <= 1) {
          discList.innerHTML = `<option value="">${t('b25_no_remotes_found')}</option>`;
        }
      } else {
        const opts = [`<option value="">${escapeHtml(tf('b25_select_remote_found', { count: st.devices.length }))}</option>`];
        for (const d of st.devices) {
          const addr = d.bdaddr || d.addr || '';
          const dname = d.name || t('bluetooth_remote_generic');
          const rssi = (typeof d.rssi === 'number') ? ` (${d.rssi} dBm)` : '';
          opts.push(`<option value="${escapeHtml(addr)}">${escapeHtml(dname)} - ${escapeHtml(addr)}${escapeHtml(rssi)}</option>`);
        }
        discList.innerHTML = opts.join('');
        if (curVal) discList.value = curVal;
      }
    }
  }

  // Shows the keys of a template: a hotspot of a slot the remote does not have is hidden, and a
  // slot where the remote has another key is drawn and named as that key. The mappings of hidden
  // keys stay in the map. Draws only; the map is not changed.
  showB25Template(id) {
    const tpl = b25TemplateById(id) || b25TemplateById(DEFAULT_B25_TEMPLATE);
    document.querySelectorAll('.b25-hotspot').forEach(b => {
      // the picture's slot is the B25 key drawn there; what the page drew is kept to draw it again
      if (!b.getAttribute('data-slot')) {
        b.setAttribute('data-slot', b.getAttribute('data-btn'));
        b.dataset.origText = b.textContent;
        b.dataset.origTitle = b.getAttribute('title') || '';
        b.dataset.origTitleKey = b.getAttribute('data-i18n-title') || '';
        b.dataset.origSize = b.style.fontSize || '';
      }
      const slot = b.getAttribute('data-slot');
      const key = b25TemplateKeyForSlot(tpl, slot);
      b.style.display = key ? '' : 'none';
      b.setAttribute('data-btn', key?.id || slot);
      b.textContent = b.dataset.origText;
      b.style.fontSize = b.dataset.origSize;
      if (b.dataset.origTitleKey) b.setAttribute('data-i18n-title', b.dataset.origTitleKey);
      else b.removeAttribute('data-i18n-title');
      b.setAttribute('title', b.dataset.origTitle);
      if (!key) return;
      if (key.label) b.textContent = key.label;
      else if (key.icon) b.innerHTML = key.icon;
      if (key.size) b.style.fontSize = key.size;
      if (key.titleKey) {
        b.setAttribute('data-i18n-title', key.titleKey);
        b.setAttribute('title', t(key.titleKey) || key.title);
      } else if (key.title) {
        b.removeAttribute('data-i18n-title');
        b.setAttribute('title', key.title);
      }
    });
    const sel = document.getElementById('b25TemplateSelect');
    if (sel) sel.value = tpl.id;
    // a selected key the remote does not have goes: the editor would name a key it cannot send
    const shownIds = [...document.querySelectorAll('.b25-hotspot')].filter(b => b.style.display !== 'none').map(b => b.getAttribute('data-btn'));
    if (this.b25SelectedBtn && shownIds.length && !shownIds.includes(this.b25SelectedBtn)) this.selectB25Button('power', false);
    this.updateB25ButtonStates?.();
  }

  // Chooses a template: it is the map's remote.template, and the default (B25) leaves the field out
  // so a map saved for it does not change. An id that names no template changes nothing.
  applyB25Template(id) {
    if (!b25TemplateById(id)) return;
    const map = this.b25MapData || (this.b25MapData = { activities: {} });
    const remote = { ...(map.remote || {}) };
    if (id === DEFAULT_B25_TEMPLATE) delete remote.template;
    else remote.template = id;
    map.remote = remote;
    this.showB25Template(id);
  }

  selectB25Button(btnId, openModal = false) {
    this.b25SelectedBtn = btnId;
    document.querySelectorAll('.b25-hotspot').forEach(b => {
      b.classList.toggle('selected', b.getAttribute('data-btn') === btnId);
    });
    const lbl = document.getElementById('b25CurrentBtnName');
    if (lbl) lbl.textContent = btnId;

    const actSel = document.getElementById('b25ActivitySelect');
    const actName = actSel ? actSel.options[actSel.selectedIndex]?.text || t('off_idle') : t('off_idle');
    const modalActLbl = document.getElementById('b25ModalActivityName');
    if (modalActLbl) modalActLbl.textContent = actName;

    const actId = actSel?.value || '-1';
    const mapping = this.b25MapData?.activities?.[actId]?.[btnId];

    this._b25Draft = mapping ? JSON.parse(JSON.stringify(mapping)) : {};
    this._b25Stage = 'short';
    this._renderB25StageForm(this._b25Draft);

    if (openModal) {
      const m = document.getElementById('b25BtnModal');
      if (m) m.style.display = 'flex';
    }
  }

  _b25StageTarget(draft, stage) {
    if (!draft || typeof draft !== 'object') return null;
    if (stage === 'longPress') return draft.longPress || null;
    if (stage === 'doublePress') return draft.doublePress || null;
    if (!draft.action && !draft.type && !draft.command && !draft.activityId && !draft.targetActivity) return null;
    return draft;
  }

  _stashB25StageForm() {
    if (!this._b25Draft) this._b25Draft = {};
    const stage = this._b25Stage || 'short';
    const type = document.getElementById('b25ActionType')?.value || 'unmapped';
    let obj = null;
    if (type === 'device_cmd') {
      const devId = document.getElementById('b25TargetDevice')?.value;
      const cmdSel = document.getElementById('b25TargetCommand');
      const cmd = cmdSel?.value;
      const selOpt = cmdSel?.selectedOptions?.[0] || cmdSel?.options?.[cmdSel?.selectedIndex];
      const cmdId = selOpt?.dataset?.cmdId || '';
      const tr = selOpt?.dataset?.tr || '';
      const plug = selOpt?.dataset?.plug || '';
      // The key's stored binding of this stage: the same device and command keep its fixed value
      // (docs/API.md 12.4), also after the command was changed and changed back in the dialog.
      const actId = document.getElementById('b25ActivitySelect')?.value || '-1';
      const stored = this._b25StageTarget(this.b25MapData?.activities?.[actId]?.[this.b25SelectedBtn], stage);
      obj = {
        action: 'device_cmd',
        type: 'device_cmd',
        deviceId: devId,
        targetDevice: devId,
        command: cmd,
        ...(cmdId ? { commandId: cmdId } : {}),
        ...(tr ? { transport: tr } : {}),
        ...(plug ? { plugin: plug } : {}),
        ...keptValue(stored, devId, cmd)
      };
    } else if (type === 'activity_start') {
      const actTarget = document.getElementById('b25TargetActivity')?.value;
      obj = {
        action: 'activity_start',
        type: 'activity_start',
        activityId: actTarget,
        targetActivity: actTarget
      };
    } else if (type === 'activity_stop') {
      obj = { action: 'activity_stop', type: 'activity_stop' };
    }

    if (stage === 'short') {
      const lp = this._b25Draft.longPress;
      const dp = this._b25Draft.doublePress;
      const lpMs = this._b25Draft.longPressMs;
      const dpMs = this._b25Draft.doublePressMs;
      this._b25Draft = obj ? { ...obj } : {};
      if (lp) this._b25Draft.longPress = lp;
      if (dp) this._b25Draft.doublePress = dp;
      if (lpMs) this._b25Draft.longPressMs = lpMs;
      if (dpMs) this._b25Draft.doublePressMs = dpMs;
    } else if (stage === 'longPress') {
      if (obj) this._b25Draft.longPress = obj;
      else delete this._b25Draft.longPress;
    } else if (stage === 'doublePress') {
      if (obj) this._b25Draft.doublePress = obj;
      else delete this._b25Draft.doublePress;
    }
    const lpIn = Number(document.getElementById('b25BtnLongMs')?.value || 0);
    const dpIn = Number(document.getElementById('b25BtnDoubleMs')?.value || 0);
    if (lpIn >= 200 && lpIn <= 2000) this._b25Draft.longPressMs = lpIn;
    else delete this._b25Draft.longPressMs;
    if (dpIn >= 150 && dpIn <= 800) this._b25Draft.doublePressMs = dpIn;
    else delete this._b25Draft.doublePressMs;
  }

  switchB25Stage(nextStage) {
    this._stashB25StageForm();
    this._b25Stage = nextStage;
    this._renderB25StageForm(this._b25Draft);
  }

  _renderB25StageForm(draft) {
    const stage = this._b25Stage || 'short';
    document.querySelectorAll('.b25-stage-tab').forEach(btn => {
      const st = btn.getAttribute('data-stage');
      btn.classList.toggle('active', st === stage);
    });
    const timingRow = document.getElementById('b25BtnTimingRow');
    if (timingRow) timingRow.style.display = stage === 'short' ? 'none' : 'grid';
    const lpEl = document.getElementById('b25BtnLongMs');
    const dpEl = document.getElementById('b25BtnDoubleMs');
    if (lpEl) lpEl.value = draft?.longPressMs ? String(draft.longPressMs) : '';
    if (dpEl) dpEl.value = draft?.doublePressMs ? String(draft.doublePressMs) : '';

    const stageObj = this._b25StageTarget(draft, stage);
    const typeSel = document.getElementById('b25ActionType');
    if (typeSel) {
      if (!stageObj) typeSel.value = 'unmapped';
      else if (stageObj.action) typeSel.value = stageObj.action;
      else if (stageObj.type) typeSel.value = stageObj.type;
      else if (stageObj.command) typeSel.value = 'device_cmd';
      else typeSel.value = 'unmapped';
      this.toggleB25ActionFields();
    }
    const devId = stageObj?.deviceId || stageObj?.targetDevice;
    if (devId) {
      const devSel = document.getElementById('b25TargetDevice');
      if (devSel) devSel.value = devId;
    }
    const actTargetId = stageObj?.activityId || stageObj?.targetActivity;
    if (actTargetId) {
      const actTargetSel = document.getElementById('b25TargetActivity');
      if (actTargetSel) actTargetSel.value = actTargetId;
    }
    this.updateB25CommandDropdown(stageObj?.command, stageObj?.commandId || '', stageObj?.transport || '', stageObj?.plugin || '');
  }

  // The plugin a binding names for a device's command (docs/API.md 3.10), '' for a command that is
  // not a plugin's. The Hub stores no plugin on most plugin commands: it finds it as
  // commandPluginId() does (the command's plugin, else the PLUGIN:<id>: of its code, else the
  // device's; device_command_plugin_id() in payload/source/net_device.h)
  bindingCommandPlugin(c, dev) {
    const code = `${c?.keyCode || ''} ${c?.raw || ''}`;
    const isPlugin = c?.transport === 'plugin' || Boolean(c?.plugin) || /(^|\s)PLUGIN:/i.test(code);
    return isPlugin ? this.commandPluginId(c, dev) : '';
  }

  // What picks one command among same-named ones of a device (docs/API.md 3.10): its id,
  // transport and plugin, each when it has one. A binding of the key editors names its command
  // with them, as the new app's do.
  commandSlot(c, dev) {
    const plugin = this.bindingCommandPlugin(c, dev);
    return {
      ...(c?.id ? { commandId: String(c.id) } : {}),
      ...(c?.transport ? { transport: c.transport } : {}),
      ...(plugin ? { plugin } : {})
    };
  }

  // Which of a device's commands a binding names, as the Hub finds it (find_device_command() in
  // payload/source/hw_action.c): by its id, else by its name (without case) with its transport
  // and plugin, else the first of its name (when the transport or plugin names no command, the
  // Hub sends nothing; the editor shows this one, and a save binds it); -1 when none
  bindingCommandIndex(cmds, b, dev) {
    const named = c => String(c?.name || '').toLowerCase() === String(b?.command || '').toLowerCase();
    const tries = [
      c => Boolean(b?.commandId) && String(c.id) === String(b.commandId),
      c => Boolean(b?.transport || b?.plugin) && named(c) && (!b.transport || c.transport === b.transport) &&
        (!b.plugin || this.bindingCommandPlugin(c, dev) === b.plugin),
      c => named(c)
    ];
    for (const test of tries) {
      const i = cmds.findIndex(test);
      if (i >= 0) return i;
    }
    return -1;
  }

  updateB25CommandDropdown(curVal, curCmdId = '', curTr = '', curPlug = '') {
    const devId = document.getElementById('b25TargetDevice')?.value;
    const cmdSel = document.getElementById('b25TargetCommand');
    if (!cmdSel) return;
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    const cmds = dev?.commands || [];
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

  toggleB25ActionFields() {
    const t = document.getElementById('b25ActionType')?.value;
    const wDev = document.getElementById('b25WrapTargetDevice');
    const wCmd = document.getElementById('b25WrapTargetCommand');
    const wAct = document.getElementById('b25WrapTargetActivity');

    if (wDev) wDev.style.display = t === 'device_cmd' ? 'block' : 'none';
    if (wCmd) wCmd.style.display = t === 'device_cmd' ? 'block' : 'none';
    if (wAct) wAct.style.display = t === 'activity_start' ? 'block' : 'none';
  }

  applyB25Mapping() {
    this._stashB25StageForm();
    const actId = document.getElementById('b25ActivitySelect')?.value || '-1';
    if (!this.b25MapData.activities) this.b25MapData.activities = {};
    if (!this.b25MapData.activities[actId]) this.b25MapData.activities[actId] = {};

    const d = this._b25Draft || {};
    const hasShort = Boolean(d.action || d.type || d.command || d.activityId || d.targetActivity);
    const hasExtra = Boolean(d.longPress || d.doublePress);
    if (!hasShort && !hasExtra) {
      delete this.b25MapData.activities[actId][this.b25SelectedBtn];
    } else {
      this.b25MapData.activities[actId][this.b25SelectedBtn] = d;
    }
    this.updateB25ButtonStates();
    const modal = document.getElementById('b25BtnModal');
    if (modal) modal.style.display = 'none';
  }

  clearB25Mapping() {
    const actId = document.getElementById('b25ActivitySelect')?.value || '-1';
    if (this.b25MapData.activities?.[actId]) {
      delete this.b25MapData.activities[actId][this.b25SelectedBtn];
    }
    this.selectB25Button(this.b25SelectedBtn, false);
    this.updateB25ButtonStates();
    const modal = document.getElementById('b25BtnModal');
    if (modal) modal.style.display = 'none';
  }

  updateB25ButtonStates() {
    const actId = document.getElementById('b25ActivitySelect')?.value || '-1';
    const actMap = this.b25MapData?.activities?.[actId] || {};
    document.querySelectorAll('.b25-hotspot').forEach(b => {
      const id = b.getAttribute('data-btn');
      const entry = actMap[id];
      const mapped = Boolean(entry && (entry.action || entry.type || entry.command || entry.activityId || entry.targetActivity || entry.longPress || entry.doublePress));
      b.classList.toggle('mapped', mapped);
      b.classList.toggle('has-multi', Boolean(entry && (entry.longPress || entry.doublePress)));
    });
  }

  async saveAllB25Mappings() {
    const btn = document.getElementById('b25SaveAllBtn');
    if (this.b25MapLoadError) {
      // Save is off then; open the page again to read the map
      showToast(tf('failed_to_load_error', { error: this.b25MapLoadError }), 'danger');
      return;
    }
    try {
      if (btn) btn.textContent = t('saving_ellipsis');
      // With the remote the Hub has now: a pairing or unpairing writes its address into the same
      // file, so this copy's address may be an older one
      const { bdaddr: _old, ...map } = this.b25MapData || {};
      const current = await this.client.getRemoteMappings();
      // the template is this page's choice, not the Hub's: take the rest of `remote` from the Hub
      const { template: _hubTemplate, ...hubRemote } = current?.remote ?? map.remote ?? {};
      const template = map.remote?.template;
      this.b25MapData = { ...map, remote: template ? { ...hubRemote, template } : hubRemote };
      await this.client.saveRemoteMappings(this.b25MapData);
      alert(t("b25_saved_hub"));
    } catch (err) {
      alert(t('save_failed', 'Save failed: ') + err.message);
    } finally {
      if (btn) btn.textContent = t('save_all_mappings');
    }
  }

  async clearAllB25Mappings() {
    const ok = await showConfirm(
      t('clear_b25_mappings_confirm', 'Clear all button mappings of the Bluetooth remote in the editor? The Hub keeps its map until you save.'),
      { title: t('clear_remote_mappings', 'Clear Remote Mappings'), okText: t('clear', 'Clear') }
    );
    if (!ok) return;

    // Only the editor's copy, keeping the remote's name and address: Save All Mappings writes it
    this.b25MapData = { ...(this.b25MapData || { remote: { name: 'Homatics B25', bdaddr: '' } }), activities: {} };
    this.updateB25ButtonStates();
    this.selectB25Button(this.b25SelectedBtn || 'power', false);
    showToast(t('b25_map_cleared', 'Mappings cleared in the editor. Save All Mappings to write the change to the Hub.'), 'info');
  }

  autoMapB25Preset() {
    const devId = document.getElementById('b25PresetBtDevice')?.value;
    const actId = document.getElementById('b25ActivitySelect')?.value || '-1';
    if (!devId) return alert(t('select_target_dev_first', 'Select target device first.'));
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    if (!dev || !dev.commands) return alert(t("dev_has_no_cmds"));

    const norm = s => String(s || '').toLowerCase().replace(/[^a-z0-9]/g, '');
    const aliases = {
      power: ['power', 'poweroff', 'standby', 'powertoggle'],
      up: ['up', 'directionup'],
      down: ['down', 'directiondown'],
      left: ['left', 'directionleft'],
      right: ['right', 'directionright'],
      select: ['ok', 'select', 'enter'],
      back: ['back', 'return', 'exit'],
      home: ['home'],
      vol_up: ['volumeup', 'volup'],
      vol_down: ['volumedown', 'voldown'],
      mute: ['mute']
    };

    if (!this.b25MapData.activities) this.b25MapData.activities = {};
    if (!this.b25MapData.activities[actId]) this.b25MapData.activities[actId] = {};

    let mapped = 0;
    Object.entries(aliases).forEach(([btn, list]) => {
      for (const a of list) {
        const cmd = dev.commands.find(c => norm(c.name) === norm(a));
        if (cmd) {
          // a key already bound to that command keeps its fixed value (docs/API.md 12.4)
          const prev = this.b25MapData.activities[actId][btn];
          this.b25MapData.activities[actId][btn] = { type: 'device_cmd', deviceId: devId, command: cmd.name,
            ...keptValue(prev, devId, cmd.name) };
          mapped++;
          Object.assign(this.b25MapData.activities[actId][btn], this.commandSlot(cmd, dev));
          break;
        }
      }
    });

    this.updateB25ButtonStates();
    alert(tf("auto_mapped_b25", { count: mapped }));
  }

  async scanB25Remote() {
    const btn = document.getElementById('b25ScanBtn');
    const log = document.getElementById('b25PairLog');
    const isScanning = btn && btn.getAttribute('data-scanning') === 'true';

    try {
      if (isScanning) {
        if (btn) btn.textContent = t('stopping_ellipsis');
        if (log) log.textContent = t('b25_stopping_scan');
        await this.client.stopScanBtRemote();
      } else {
        if (btn) {
          btn.textContent = t('b25_starting_scan');
          btn.classList.remove('btn-primary');
          btn.classList.add('btn-warning');
          btn.setAttribute('data-scanning', 'true');
        }
        if (log) log.textContent = t('b25_scanning_pairing_hint');
        await this.client.scanBtRemote();
      }
      const st = await this.client.getBtRemotePairStatus().catch(() => null);
      if (st) this.updateB25StatusUI(st);
    } catch (err) {
      if (log) log.textContent = tf(isScanning ? 'b25_stop_scan_error' : 'b25_scan_error', { error: err.message });
      const st = await this.client.getBtRemotePairStatus().catch(() => null);
      if (st) this.updateB25StatusUI(st);
    }
  }

  async pairB25Remote() {
    const addr = document.getElementById('b25DiscoveredList')?.value;
    const log = document.getElementById('b25PairLog');
    const btn = document.getElementById('b25PairBtn');
    if (!addr) return alert(t("select_discovered_remote", "Select a discovered remote first."));
    try {
      if (btn) btn.disabled = true;
      if (log) log.textContent = tf('b25_pairing_with', { addr: addr });
      await this.client.pairBtRemote(addr);
      if (log) log.textContent = tf('b25_pairing_started', { addr: addr });
      setTimeout(async () => {
        const st = await this.client.getBtRemotePairStatus().catch(() => null);
        if (st) this.updateB25StatusUI(st);
      }, 1500);
    } catch (err) {
      if (log) log.textContent = tf('pairing_failed_error', { error: err.message });
    } finally {
      if (btn) btn.disabled = false;
    }
  }

  async unpairB25Remote() {
    const log = document.getElementById('b25PairLog');
    const btn = document.getElementById('b25UnpairBtn');
    const name = document.getElementById('b25PairedName')?.textContent || 'Homatics B25';
    if (!await showConfirm(t('b25_unpair_confirm'), { title: tf('b25_unpair_title', { name }), okText: t('unpair', 'Unpair') })) return;
    try {
      if (btn) btn.disabled = true;
      await this.client.unpairBtRemote();
      // the editor's copy too: the status line falls back to it
      if (this.b25MapData?.remote) delete this.b25MapData.remote.bdaddr;
      if (this.b25MapData) delete this.b25MapData.bdaddr;
      if (log) log.textContent = t('b25_unpaired');
      const st = await this.client.getBtRemotePairStatus().catch(() => null);
      if (st) this.updateB25StatusUI(st);
    } catch (err) {
      if (log) log.textContent = t('unpair_failed') + err.message;
    } finally {
      if (btn) btn.disabled = Boolean(this.b25BtStopped);
    }
  }

}
