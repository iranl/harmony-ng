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
  safeImportName,
  climateOptions,
  climateMatch,
  storedCommandBytes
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
import { HarmonyAppDevicesStudio } from './app_devices_studio.js';
import { showAlert } from './app_icons_ui.js';
import { deviceUsersOf, deviceUsersText } from './decision_dialogs.js';

export class HarmonyAppDevicesIrdb extends HarmonyAppDevicesStudio {
  async searchIrdb() {
    const q = document.getElementById('irdbSearch')?.value.trim();
    const src = document.getElementById('irdbSource')?.value || 'all';
    const status = document.getElementById('irdbStatus');
    const log = document.getElementById('irdbLog');
    const resBox = document.getElementById('irdbResults');

    if (status) status.textContent = t('irdb_searching_index');
    if (log) log.textContent = tf('irdb_searching_for', { query: q, source: src });

    try {
      let entries = [];
      if (src === 'all') {
        const [a, b] = await Promise.all([loadIrdSource('irdb'), loadIrdSource('flipper')]);
        entries = a.concat(b);
      } else {
        entries = await loadIrdSource(src);
      }
      const matches = rankIrdEntries(entries, q);
      if (status) status.textContent = tf('irdb_found_files', { count: matches.length });

      if (resBox) {
        resBox.style.display = matches.length ? 'block' : 'none';
        resBox.innerHTML = matches.map(m => `
          <button type="button" class="btn btn-xs btn-ghost irdb-pick" data-path="${escapeHtml(m.path)}" data-source="${escapeHtml(m.source)}" style="width: 100%; text-align: start; margin-bottom: 4px;">
            <strong>[${sourceLabel(m.source)}]</strong> ${escapeHtml(m.label || m.path)}
          </button>
        `).join('');

        resBox.querySelectorAll('.irdb-pick').forEach(b => {
          b.addEventListener('click', () => {
            const p = b.getAttribute('data-path');
            const s = b.getAttribute('data-source');
            const pathInp = document.getElementById('irdbPath');
            if (pathInp) {
              pathInp.value = p;
              pathInp.dataset.source = s;
              pathInp.dataset.picked = p;
            }
            this.fetchSelectedIrdbFile();
          });
        });
      }
    } catch (err) {
      if (status) status.textContent = tf('search_failed_error', { error: err.message });
    }
  }

  async fetchSelectedIrdbFile() {
    const pathInp = document.getElementById('irdbPath');
    const p = pathInp?.value.trim();
    const activeSrc = document.getElementById('irdbSource')?.value;
    let s = pathInp?.dataset.source || activeSrc || 'flipper';
    // a typed path or URL: its source from its look; a picked search result keeps its own
    if (p !== pathInp?.dataset.picked || /^https?:\/\//i.test(p)) {
      if (/smartir|smartHomeHub|climate/i.test(p)) s = 'smartir';
      else if (/flipper/i.test(p)) s = 'flipper';
      else if (/\.csv$/i.test(p)) s = 'irdb';
      else if (/\.(conf|lircd)/i.test(p)) s = 'lirc';
    }
    const status = document.getElementById('irdbStatus');

    if (!p) return alert(t("select_file_path_first"));
    try {
      if (status) status.textContent = t('irdb_loading_file');
      const text = await fetchIrdFile(p, s);
      const rows = parseIrText(text, s, p);
      this.renderIrdbPreview(rows);
    } catch (err) {
      if (status) status.textContent = tf('irdb_file_load_failed', { error: err.message });
    }
  }

  parsePastIrdb() {
    const paste = document.getElementById('irdbPaste')?.value.trim();
    if (!paste) return alert(t("paste_code_first"));
    const rows = parseIrText(paste, 'custom', '');
    this.renderIrdbPreview(rows);
  }

  renderIrdbPreview(rows = []) {
    const previewBox = document.getElementById('irdbPreview');
    const status = document.getElementById('irdbStatus');
    if (!previewBox) return;

    previewBox.style.display = 'block';
    if (!rows.length) {
      previewBox.innerHTML = `<div class="muted mini">${t('irdb_no_valid_commands')}</div>`;
      return;
    }

    let room = null; // bytes devices.json may still grow on the Hub (null: not known)
    const updateIrdbCount = () => {
      const checked = previewBox.querySelectorAll('.irdb-cmd-cb:checked').length;
      if (status) {
        const bytes = this.irdbChosenBytes();
        status.textContent = tf('irdb_parsed_selected', { count: rows.length, checked: checked })
          + (checked > 255 ? ' ' + t('irdb_ac_too_many') : '')
          + (room === null ? '' : ' ' + tf('irdb_size_room', { size: Math.ceil(bytes / 1024), room: Math.max(0, Math.floor(room / 1024)) })
            + (bytes >= room ? ' ' + t('irdb_too_large') : ''));
      }
    };
    this.irdbFreeBytes().then(r => { room = r; updateIrdbCount(); });

    // An air conditioner file (SmartIR climate): every state is a code. The picker keeps Off and
    // the chosen modes, fan speeds, swing and temperature range, so the device stays small.
    const ac = climateOptions(rows);
    // more states than a remote takes: nothing but Off is ticked, the user picks first
    const acFirst = !!ac && rows.filter(r => r.raw || r.keycode).length > 255;
    const acBox = (key, list) => list.length ? `
      <div class="mini" style="display:flex; gap:8px; flex-wrap:wrap; align-items:center; margin-bottom:4px;">
        <span class="muted">${escapeHtml(t(key))}</span>
        ${list.map(v => `<label style="display:inline-flex; align-items:center; gap:3px;"><input type="checkbox" class="irdb-ac" data-kind="${key}" value="${escapeHtml(v)}" ${acFirst && key === 'irdb_ac_modes' ? '' : 'checked'}>${escapeHtml(v.replace(/_/g, ' '))}</label>`).join('')}
      </div>` : '';
    const acHtml = !ac ? '' : `
      <div id="irdbAcPicker" style="margin-bottom:8px; padding-bottom:6px; border-bottom:1px solid var(--border);">
        <div class="mini" style="font-weight:600; margin-bottom:4px;">${escapeHtml(t('irdb_ac_title'))}</div>
        <div class="mini muted" style="margin-bottom:4px;">${escapeHtml(t('irdb_ac_help'))}</div>
        ${acBox('irdb_ac_modes', ac.modes)}${acBox('irdb_ac_fans', ac.fans)}${acBox('irdb_ac_swing', ac.swings)}
        ${ac.min === null ? '' : `
        <div class="mini" style="display:flex; gap:6px; align-items:center;">
          <span class="muted">${escapeHtml(t('irdb_ac_temps'))}</span>
          <input type="number" id="irdbAcMin" class="form-control" style="width:70px; padding:2px 4px;" step="0.5" min="${ac.min}" max="${ac.max}" value="${ac.min}">
          <span>–</span>
          <input type="number" id="irdbAcMax" class="form-control" style="width:70px; padding:2px 4px;" step="0.5" min="${ac.min}" max="${ac.max}" value="${ac.max}">
        </div>`}
      </div>`;

    previewBox.innerHTML = `${acHtml}
      <div style="display:flex; justify-content:space-between; align-items:center; margin-bottom:8px; padding-bottom:6px; border-bottom:1px solid var(--border);">
        <div style="display:flex; gap:6px;">
          <button type="button" id="btnIrdbSelectAll" class="btn btn-xs btn-secondary" style="padding:2px 8px; font-size:11px;">${t('select_all')}</button>
          <button type="button" id="btnIrdbSelectNone" class="btn btn-xs btn-ghost" style="padding:2px 8px; font-size:11px;">${t('select_none')}</button>
        </div>
      </div>
      <div id="irdbCheckboxesList">
        ${rows.map((r, i) => `
          <label style="display: flex; align-items: center; gap: 8px; font-size: 11px; margin-bottom: 4px; cursor: pointer;">
            <input type="checkbox" class="irdb-cmd-cb" data-row="${i}" data-name="${escapeHtml(r.name)}" data-keycode="${escapeHtml(r.keycode || '')}" data-raw="${escapeHtml(r.raw || '')}" ${!(r.raw || r.keycode) ? 'disabled' : acFirst && r.climate ? '' : 'checked'}>
            <span><strong>${escapeHtml(r.name)}</strong> (${escapeHtml(r.meta)})</span>
          </label>
        `).join('')}
      </div>
    `;

    document.getElementById('btnIrdbSelectAll')?.addEventListener('click', () => {
      previewBox.querySelectorAll('.irdb-cmd-cb').forEach(cb => { cb.checked = !cb.disabled; });
      updateIrdbCount();
    });
    document.getElementById('btnIrdbSelectNone')?.addEventListener('click', () => {
      previewBox.querySelectorAll('.irdb-cmd-cb').forEach(cb => { cb.checked = false; });
      updateIrdbCount();
    });
    previewBox.querySelectorAll('.irdb-cmd-cb').forEach(cb => {
      cb.addEventListener('change', updateIrdbCount);
    });
    if (ac) {
      // a change in the picker ticks exactly the rows in the choice (rows that cannot be sent stay off)
      const applyAc = () => {
        const picked = kind => [...previewBox.querySelectorAll(`.irdb-ac[data-kind="${kind}"]`)].filter(c => c.checked).map(c => c.value);
        const num = (id, d) => { const v = parseFloat(document.getElementById(id)?.value); return Number.isFinite(v) ? v : d; };
        const sel = { modes: picked('irdb_ac_modes'), fans: picked('irdb_ac_fans'), swings: picked('irdb_ac_swing'),
          min: num('irdbAcMin', ac.min), max: num('irdbAcMax', ac.max) };
        previewBox.querySelectorAll('.irdb-cmd-cb').forEach(cb => {
          if (!cb.disabled) cb.checked = climateMatch(rows[Number(cb.getAttribute('data-row'))], sel);
        });
        updateIrdbCount();
      };
      previewBox.querySelectorAll('.irdb-ac, #irdbAcMin, #irdbAcMax').forEach(el => el.addEventListener('change', applyAc));
    }
    updateIrdbCount();
  }

  // What devices.json may still grow before the Hub refuses a save (configMaxBytes in /api/status);
  // null when the Hub does not say (an older firmware) or cannot be reached
  async irdbFreeBytes() {
    try {
      const s = await this.client.getStatus();
      if (s && Number.isFinite(s.devicesBytes) && Number.isFinite(s.configMaxBytes)) return s.configMaxBytes - s.devicesBytes;
    } catch (_) { /* unknown: the Hub still refuses a save that is too large */ }
    return null;
  }

  // About the bytes the ticked rows add to devices.json: a command the device already has under
  // the same name is replaced (commands-batch), so only the difference counts
  irdbChosenBytes() {
    const prefix = document.getElementById('irdbPrefix')?.value || '';
    const devId = document.getElementById('manageDeviceSelect')?.value || document.getElementById('irdbDevice')?.value;
    const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
    const have = new Map((dev?.commands || []).map(c => [c.name, storedCommandBytes(c.name, c.raw || c.keyCode)]));
    let bytes = 0;
    document.querySelectorAll('.irdb-cmd-cb:checked').forEach(cb => {
      const name = prefix + cb.getAttribute('data-name');
      bytes += storedCommandBytes(name, cb.getAttribute('data-raw') || cb.getAttribute('data-keycode')) - (have.get(name) || 0);
      have.delete(name);
    });
    return bytes;
  }

  async saveSelectedIrdbCommands() {
    const devId = document.getElementById('manageDeviceSelect')?.value || document.getElementById('irdbDevice')?.value;
    const prefix = document.getElementById('irdbPrefix')?.value || '';
    if (!devId) return alert(t('select_device_first_dot', 'Select a device first.'));

    const targetDev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    // No port: an imported command follows the device's Blaster Assignment

    const cmdPayloads = [];
    document.querySelectorAll('.irdb-cmd-cb:checked').forEach(cb => {
      const name = prefix + cb.getAttribute('data-name');
      const raw = cb.getAttribute('data-raw');
      const key = cb.getAttribute('data-keycode');
      if (raw) {
        cmdPayloads.push({ name, raw, repeats: 3 });
      } else if (key) {
        cmdPayloads.push({ name, raw: key, repeats: 3 });
      }
    });

    if (!cmdPayloads.length) return alert(t("no_cmds_selected"));
    // an air conditioner file: a remote takes at most 255 commands of a device
    if (document.getElementById('irdbAcPicker') && cmdPayloads.length > 255) return alert(t('irdb_ac_too_many'));
    // the Hub keeps devices.json under 1 MB: refused before the first piece is sent
    const room = await this.irdbFreeBytes();
    if (room !== null && this.irdbChosenBytes() >= room) return alert(t('irdb_too_large'));
    try {
      const res = await this.client.saveBatchCommands(devId, cmdPayloads);
      if (res && !res.ok && res.count) {
        // earlier pieces were saved: say how many, and show them
        alert(tf("imported_cmds_to", { count: res.count, device: targetDev?.name || devId }) + ' '
          + t('import_failed', 'Import failed: ') + (res.error || t('hub_did_not_save_cmds')));
        await this.refreshData();
        this.renderIrView(devId);
        return;
      }
      if (!res || !res.ok) throw new Error(res?.error || t('hub_did_not_save_cmds'));
      alert(tf("imported_cmds_to", { count: cmdPayloads.length, device: targetDev?.name || devId }));
      await this.refreshData();
      this.renderIrView(devId);
    } catch (err) {
      alert(t('import_failed', 'Import failed: ') + err.message);
    }
  }

  async captureIrSignal() {
    const status = document.getElementById('wizardLearnStatus');
    const rawBox = document.getElementById('wizardRaw');
    const necBox = document.getElementById('wizardNec');
    const keyBox = document.getElementById('wizardKeycode');

    try {
      if (status) status.textContent = t('irdb_listening');
      const res = await this.client.captureIr();
      if (res && res.raw) {
        if (rawBox) rawBox.value = res.raw;
        if (necBox && res.nec) necBox.value = res.nec;
        if (keyBox && res.keycode) keyBox.value = res.keycode;
        /* a learned code keeps every frame of the press, and a tap sends them all */
        if (status) {
          status.textContent = res.frames
            ? tf('irdb_captured_frames', { frames: res.frames, ms: Math.round((res.duration_us || 0) / 1000) })
            : tf('irdb_captured_signal', { mode: res.mode || 'raw' });
        }
      } else {
        if (status) status.textContent = t('irdb_no_signal');
      }
    } catch (err) {
      if (status) status.textContent = tf('irdb_capture_failed', { error: err.message });
    }
  }

  async testLearnedIrSignal() {
    const raw = document.getElementById('wizardRaw')?.value.trim();
    const nec = document.getElementById('wizardNec')?.value.trim();
    const keycode = document.getElementById('wizardKeycode')?.value.trim();
    const mode = document.getElementById('wizardMode')?.value || 'auto';
    const proto = document.getElementById('wizardProtocol')?.value || '2';
    const devId = document.getElementById('wizardDevice')?.value;
    const status = document.getElementById('wizardLearnStatus');

    try {
      if (status) status.textContent = t('irdb_sending_test');
      await this.client.testLearnedIr({ deviceId: devId, raw, nec, keycode, mode, protocolId: proto });
      if (status) status.textContent = t('irdb_test_sent');
    } catch (err) {
      if (status) status.textContent = tf('test_failed_error', { error: err.message });
    }
  }

  async saveLearnedIrCommand() {
    const devId = document.getElementById('wizardDevice')?.value;
    const name = document.getElementById('wizardCommandName')?.value.trim();
    const raw = document.getElementById('wizardRaw')?.value.trim();
    const nec = document.getElementById('wizardNec')?.value.trim();
    const keycode = document.getElementById('wizardKeycode')?.value.trim();
    const mode = document.getElementById('wizardMode')?.value || 'auto';
    const protocol = document.getElementById('wizardProtocol')?.value || '2';
    const status = document.getElementById('wizardLearnStatus');

    if (!devId || !name) return alert(t("dev_cmd_name_required"));

    try {
      if (status) status.textContent = t('saving_command');
      const res = await this.client.saveLearnedCommand({ deviceId: devId, name, raw, nec, keycode, mode, protocol });
      /* /ir/command answers 200 with ok:false when it stored nothing (e.g. unknown device) */
      if (res && res.ok === false) throw new Error(t('hub_did_not_store_cmd'));
      if (status) status.innerHTML = `<span style="color:var(--success)">✓ ${t('command_saved_excl')}</span>`;
      await this.refreshData();
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  populateVerifyDropdowns() {
    const devSel = document.getElementById('verifyDevice');
    const cmdSel = document.getElementById('verifyCommand');
    if (!devSel || !cmdSel) return;
    const devs = this.inventory.devices || [];
    devSel.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');

    const updateCmds = () => {
      const d = devs.find(x => String(x.id) === String(devSel.value));
      cmdSel.innerHTML = (d?.commands || []).map(c => `<option value="${escapeHtml(c.name)}">${escapeHtml(c.name)}</option>`).join('');
    };
    devSel.onchange = updateCmds;
    updateCmds();
  }

  async sendVerifyTestCommand() {
    const devId = document.getElementById('verifyDevice')?.value;
    const cmd = document.getElementById('verifyCommand')?.value;
    const status = document.getElementById('wizardVerifyStatus');
    if (!devId || !cmd) return alert(t("select_dev_cmd_first"));
    try {
      if (status) status.textContent = tf('sending_name', { name: cmd });
      await this.client.sendCommand(devId, cmd);
      if (status) status.textContent = tf('sent_name_ok', { name: cmd });
    } catch (err) {
      if (status) status.textContent = tf('send_failed_error', { error: err.message });
    }
  }

  populateManageDevices(selectedId = null) {
    const sel = document.getElementById('manageDeviceSelect');
    const editor = document.getElementById('storedDeviceEditor');
    if (!sel || !editor) return;

    const previousId = selectedId || sel.value;
    const devs = this.inventory.devices || [];
    sel.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');

    if (previousId && devs.some(d => String(d.id) === String(previousId))) {
      sel.value = String(previousId);
    }

    const render = () => {
      const dev = devs.find(d => String(d.id) === String(sel.value));
      if (!dev) { editor.innerHTML = ''; return; }
      const cp = dev.control_port > 0 ? dev.control_port : 7;

      editor.innerHTML = `
        <div class="card" style="margin-bottom: 12px;">
          <h3 style="font-size: 15px; margin-bottom: 8px;">${t('device_details_card', 'Device Details')}</h3>
          <div class="row">
            <div><label>${t('name_lbl', 'Name')}</label><input id="mgrDevName" class="form-control" value="${escapeHtml(dev.name || '')}"></div>
            <div><label>${t('type_lbl', 'Type')}</label><input id="mgrDevType" class="form-control" value="${dev.type || ''}"></div>
          </div>
          <div class="row" style="margin-top: 8px;">
            <div><label>${t('manufacturer_lbl', 'Manufacturer')}</label><input id="mgrDevMan" class="form-control" value="${escapeHtml(dev.manufacturer || '')}"></div>
            <div><label>${t('model_lbl', 'Model')}</label><input id="mgrDevMod" class="form-control" value="${escapeHtml(dev.model || '')}"></div>
          </div>
          <div style="margin-top: 10px;">
            <label>${t('ir_blaster_assignment_lbl', 'IR Blaster Assignment')}</label>
            <div style="display: flex; gap: 12px; flex-wrap: wrap;">
              <label style="display: flex; align-items: center; gap: 6px;"><input type="checkbox" id="mgrBlasterInternal" value="4" ${(cp & 4) ? 'checked' : ''}>${t('hub_internal', 'Hub Internal')}</label>
              <label style="display: flex; align-items: center; gap: 6px;"><input type="checkbox" id="mgrBlasterP1" value="1" ${(cp & 1) ? 'checked' : ''}>${t('blaster_port_1', 'Blaster Port 1')}</label>
              <label style="display: flex; align-items: center; gap: 6px;"><input type="checkbox" id="mgrBlasterP2" value="2" ${(cp & 2) ? 'checked' : ''}>${t('blaster_port_2', 'Blaster Port 2')}</label>
            </div>
          </div>
          <div class="actions" style="margin-top: 12px; display: flex; justify-content: space-between;">
            <button type="button" id="btnMgrSaveDev" class="btn btn-sm btn-primary">${t('save_device_details_btn', 'Save Device Details')}</button>
            <button type="button" id="btnMgrDelDev" class="btn btn-sm btn-danger">${t('delete_device_btn', 'Delete Device')}</button>
          </div>
        </div>

        <div class="card" style="margin-bottom: 12px;">
          <h3 style="font-size: 15px; margin-bottom: 8px;">${t('power_mgmt_card', 'Power Management')}</h3>
          <label style="display: flex; align-items: center; gap: 6px;">
            <input type="checkbox" id="mgrDevAlwaysOn" ${dev.is_power_always_on ? 'checked' : ''}>
            <span>${t('always_on_leave_powered')}</span>
          </label>
          <div style="margin-top: 8px;">
            <label>${t('warmup_delay_ms', 'Warmup Delay (ms)')}</label>
            <input id="mgrDevPowerDelay" type="number" class="form-control" value="${dev.power_on_delay || 1500}">
          </div>
          <div class="actions" style="margin-top: 12px;">
            <button type="button" id="btnMgrSavePower" class="btn btn-sm btn-secondary">${t('save_power_settings_btn', 'Save Power Settings')}</button>
          </div>
        </div>

        <div class="card" style="margin-bottom: 12px;">
          <h3 style="font-size: 15px; margin-bottom: 8px;">${t('mqtt_conn_card', 'MQTT Connection')}</h3>
          <label style="display: flex; align-items: center; gap: 6px;">
            <input type="checkbox" id="mgrDevMqttEnabled" ${dev.mqttEnabled ? 'checked' : ''}>
            <span>${t('publish_presses_mqtt')}</span>
          </label>
          <div class="row" style="margin-top: 8px;">
            <div>
              <label>${t('topic_template_lbl', 'Topic Template')}</label>
              <input id="mgrDevMqttTopic" class="form-control" value="${escapeHtml(dev.mqttTopic || '{root}/button/{device}/{command}')}">
              <div style="display:flex; gap:4px; margin-top:4px; flex-wrap:wrap;">
                <button type="button" class="btn btn-xs btn-ghost btn-insert-token" data-token="{root}">{root}</button>
                <button type="button" class="btn btn-xs btn-ghost btn-insert-token" data-token="{device}">{device}</button>
                <button type="button" class="btn btn-xs btn-ghost btn-insert-token" data-token="{command}">{command}</button>
                <button type="button" class="btn btn-xs btn-ghost btn-insert-token" data-token="{state}">{state}</button>
              </div>
            </div>
            <div><label>${t('pulse_ms_lbl')}</label><input id="mgrDevMqttPulse" type="number" class="form-control" value="${dev.mqttPulseMs || 1000}"></div>
          </div>
          <div class="actions" style="margin-top: 12px; display: flex; gap: 8px;">
            <button type="button" id="btnMgrSaveMqtt" class="btn btn-sm btn-secondary">${t('save_mqtt_btn', 'Save MQTT')}</button>
            <button type="button" id="btnMgrTestMqtt" class="btn btn-sm btn-ghost">${t('test_pulse_btn', 'Test Pulse')}</button>
          </div>
        </div>

        <div class="card">
          <div style="display: flex; justify-content: space-between; align-items: center; margin-bottom: 8px;">
            <h3 style="font-size: 15px; margin: 0;">${t('saved_commands_count')} (<span id="mgrCmdCount">${(dev.commands || []).length}</span>)</h3>
            <span class="muted mini">${escapeHtml(tf('device_with_name', { name: dev.name || dev.id }))}</span>
          </div>
          <div style="margin-bottom: 8px;">
            <input type="text" id="mgrCmdSearch" class="form-control" placeholder="${t('ph_search_cmds')}">
          </div>
          <div id="mgrCmdsList" style="display: flex; flex-direction: column; gap: 6px; max-height: 280px; overflow-y: auto;">
          </div>
        </div>
      `;

      editor.querySelectorAll('.btn-insert-token').forEach(tb => {
        tb.addEventListener('click', () => {
          const inp = editor.querySelector('#mgrDevMqttTopic');
          if (inp) {
            const token = tb.getAttribute('data-token');
            inp.value = inp.value ? `${inp.value}/${token}` : token;
          }
        });
      });

      editor.querySelector('#btnMgrSaveDev')?.addEventListener('click', async () => {
        let cpVal = 0;
        if (editor.querySelector('#mgrBlasterInternal')?.checked) cpVal |= 4;
        if (editor.querySelector('#mgrBlasterP1')?.checked) cpVal |= 1;
        if (editor.querySelector('#mgrBlasterP2')?.checked) cpVal |= 2;
        await this.client.saveDeviceDetails({
          deviceId: dev.id,
          name: editor.querySelector('#mgrDevName').value,
          type: editor.querySelector('#mgrDevType').value,
          manufacturer: editor.querySelector('#mgrDevMan').value,
          model: editor.querySelector('#mgrDevMod').value,
          controlPort: cpVal
        });
        alert(t("device_details_saved"));
        await this.refreshData();
        this.populateManageDevices(dev.id);
      });

      editor.querySelector('#btnMgrDelDev')?.addEventListener('click', async () => {
        if (!await showConfirm(tf('delete_device_confirm', { name: dev.name }, 'Delete device {name}?'), { title: t('delete_device', 'Delete Device'), okText: t('delete', 'Delete') })) return;
        try {
          await this.client.deleteDevice(dev.id);
        } catch (err) {
          const users = deviceUsersOf(err);
          if (users) await showAlert(deviceUsersText(users), { title: t('device_in_use_title', 'Device in use'), icon: '⚠️' });
          else alert(tf('error_msg', { error: err.message }));
          return;
        }
        alert(t("device_deleted"));
        await this.refreshData();
        this.populateManageDevices();
      });

      editor.querySelector('#btnMgrSavePower')?.addEventListener('click', async () => {
        await this.client.saveDevicePower({
          deviceId: dev.id,
          isPowerAlwaysOn: editor.querySelector('#mgrDevAlwaysOn').checked ? 1 : 0,
          powerOnDelay: Number(editor.querySelector('#mgrDevPowerDelay').value) || 1500
        });
        alert(t("power_saved"));
        await this.refreshData();
        this.populateManageDevices(dev.id);
      });

      editor.querySelector('#btnMgrSaveMqtt')?.addEventListener('click', async () => {
        await this.client.saveDeviceMqtt({
          deviceId: dev.id,
          mqttEnabled: editor.querySelector('#mgrDevMqttEnabled').checked ? 1 : 0,
          mqttTopic: editor.querySelector('#mgrDevMqttTopic').value,
          mqttPulseMs: Number(editor.querySelector('#mgrDevMqttPulse').value) || 1000
        });
        alert(t("mqtt_saved"));
        await this.refreshData();
        this.populateManageDevices(dev.id);
      });

      editor.querySelector('#btnMgrTestMqtt')?.addEventListener('click', async () => {
        const mgrTopic = editor.querySelector('#mgrDevMqttTopic')?.value?.trim();
        const mgrPulse = Number(editor.querySelector('#mgrDevMqttPulse')?.value) || 1000;
        await this.client.testDeviceMqtt({
          deviceId: dev.id,
          device: dev.name || dev.id,
          command: 'PowerToggle',
          topic: mgrTopic,
          pulseMs: mgrPulse
        });
        alert(t("test_mqtt_pulse_sent"));
      });

      const renderCmds = (filter = '') => {
        const q = filter.trim().toLowerCase();
        const allCmds = dev.commands || [];
        // Sort with friendly named commands first (letters), numbers grouped together
        const sortedCmds = [...allCmds].sort((a, b) => {
          const aIsNum = /^\d+$/.test(a.name || '');
          const bIsNum = /^\d+$/.test(b.name || '');
          if (aIsNum && !bIsNum) return 1;
          if (!aIsNum && bIsNum) return -1;
          return (a.name || '').localeCompare(b.name || '');
        });
        const filtered = q ? sortedCmds.filter(c => (c.name || '').toLowerCase().includes(q)) : sortedCmds;
        const listEl = editor.querySelector('#mgrCmdsList');
        const countEl = editor.querySelector('#mgrCmdCount');
        if (countEl) countEl.textContent = q ? `${filtered.length} / ${allCmds.length}` : allCmds.length;
        if (!listEl) return;
        if (!filtered.length) {
          listEl.innerHTML = `<div class="muted mini" style="padding: 12px; text-align: center;">${allCmds.length === 0 ? t('no_cmds_saved_for_device') : t('no_cmds_matching_search')}</div>`;
          return;
        }
        listEl.innerHTML = filtered.map(c => `
          <div class="queue-row" style="display: flex; justify-content: space-between; align-items: center; padding: 6px 8px; border: 1px solid var(--border); border-radius: var(--radius-sm); margin-bottom: 4px; background: rgba(255,255,255,0.02);">
            <div>
              <strong style="font-size: 13px;">${escapeHtml(c.name)}</strong>
              <div class="muted mini">${escapeHtml(tf('cmd_meta_protocol', { protocol: c.protocolId || c.protocol_id || 'IR' }))}${c.learned ? ` • ${t('cmd_meta_learned')}` : ''}${c.raw ? ` • ${t('lab_badge_raw')}` : ''}</div>
            </div>
            <div style="display: flex; gap: 6px;">
              <button type="button" class="btn btn-xs btn-primary btn-mgr-test-cmd" data-cmd="${escapeHtml(c.name)}">${t('send')}</button>
              <button type="button" class="btn btn-xs btn-danger btn-mgr-del-cmd" data-cmd="${escapeHtml(c.name)}">${t('delete')}</button>
            </div>
          </div>
        `).join('');

        listEl.querySelectorAll('.btn-mgr-test-cmd').forEach(b => {
          b.addEventListener('click', () => this.client.sendCommand(dev.id, b.getAttribute('data-cmd')));
        });

        listEl.querySelectorAll('.btn-mgr-del-cmd').forEach(b => {
          b.addEventListener('click', async () => {
            const cmd = b.getAttribute('data-cmd');
            if (!await showConfirm(tf('delete_cmd_confirm', { name: cmd }, 'Delete command {name}?'), { title: t('delete_cmd', 'Delete Command'), okText: t('delete', 'Delete') })) return;
            await this.client.deleteCommand(dev.id, cmd);
            await this.refreshData();
            render();
          });
        });
      };

      const searchInput = editor.querySelector('#mgrCmdSearch');
      if (searchInput) {
        searchInput.addEventListener('input', (e) => renderCmds(e.target.value));
      }
      renderCmds();
    };

    sel.onchange = render;
    render();
  }

  /* -------------------------------------------------------------
   * 6. Bulk IR Test View (Lab)
   * ------------------------------------------------------------- */
}
