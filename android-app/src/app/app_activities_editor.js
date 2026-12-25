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
import { HarmonyAppActivitiesView } from './app_activities_view.js';

// Step lists of the device power dialog (app_devices_studio.js): their steps belong to one device
const POWER_STEP_LISTS = new Set(['powerOnStepsList', 'powerOffStepsList']);

// Device a step row shows, and whether it is locked. A device's own power steps always go to
// that device (the Hub ignores their deviceId, which the migration stores as "0"), so the power
// dialog shows that device, locked; it used to show the first device in the list, whose commands
// a new step then offered. Activity steps keep their own device, else the first one.
import { keptValue } from './binding_value.js';
import { isIfStep, keptContract, stepContract } from './step_contract.js';

export function stepDeviceChoice(containerId, initialData, devices, powerSeqOwnerId) {
  if (POWER_STEP_LISTS.has(containerId) && powerSeqOwnerId) {
    return { devId: String(powerSeqOwnerId), locked: true };
  }
  const devId = initialData?.deviceId ? String(initialData.deviceId) : String(devices[0]?.id ?? '');
  return { devId, locked: false };
}

const stepButtonsHtml = () => `
      <div style="display: flex; gap: 3px; align-items: center;">
        <button type="button" class="btn btn-xs btn-ghost btn-step-up" title="${t('move_up')}">↑</button>
        <button type="button" class="btn btn-xs btn-ghost btn-step-down" title="${t('move_down')}">↓</button>
        <button type="button" class="btn btn-xs btn-danger btn-step-del" title="${t('delete')}">✕</button>
      </div>`;

export class HarmonyAppActivitiesEditor extends HarmonyAppActivitiesView {
  openActivityEditor(act) {
    if (this.userRole === 'user') return;
    const box = document.getElementById('actEditorBox');
    if (!box) return;
    box.style.display = 'block';

    const actNav = document.getElementById('actEditTabsNav');
    if (actNav) {
      actNav.querySelectorAll('.segmented-btn').forEach((b, idx) => b.classList.toggle('active', idx === 0));
      const pProfile = document.getElementById('actTabPanelProfile');
      const pStart = document.getElementById('actTabPanelStart');
      const pStop = document.getElementById('actTabPanelStop');
      if (pProfile) pProfile.style.display = 'block';
      if (pStart) pStart.style.display = 'none';
      if (pStop) pStop.style.display = 'none';
    }

    const titleEl = document.getElementById('actEditorTitle');
    const idInput = document.getElementById('actEditId');
    const nameInput = document.getElementById('actEditName');
    const typeSelect = document.getElementById('actEditType');
    const iconInput = document.getElementById('actEditIcon');
    const orderInput = document.getElementById('actEditOrder');
    const delBtn = document.getElementById('actDeleteBtn');

    let iconVal = act ? (act.icon || 'watchtv.png') : 'watchtv.png';
    if (!iconVal.endsWith('.png')) iconVal += '.png';
    if (iconInput) {
      iconInput.querySelectorAll('option[data-legacy]').forEach(o => o.remove());
      iconInput.value = iconVal;
      if (!iconInput.value) {
        // Older configs stored stock image names; keep them until a keyword is picked
        const opt = document.createElement('option');
        opt.dataset.legacy = '1';
        opt.value = iconVal;
        opt.textContent = this.formatIconDisplayName(iconVal);
        iconInput.appendChild(opt);
        iconInput.value = iconVal;
      }
      this.updateBadgeForSelect(iconInput, 'actIconPreviewBadge');
    }

    if (act) {
      if (titleEl) titleEl.textContent = tf('edit_activity_name', { name: act.name });
      if (idInput) idInput.value = act.id;
      if (nameInput) nameInput.value = act.name || '';
      if (typeSelect) typeSelect.value = act.type || 'Custom';
      if (orderInput) orderInput.value = Number.isFinite(Number(act.order)) ? Number(act.order) : 1;
      if (delBtn) delBtn.style.display = (String(act.id) === '-1') ? 'none' : 'block';
    } else {
      if (titleEl) titleEl.textContent = t('create_new_activity');
      if (idInput) idInput.value = '';
      if (nameInput) nameInput.value = '';
      if (typeSelect) typeSelect.value = 'Custom';
      if (orderInput) {
        /* a new activity goes last: the Hub lists activities by this order */
        const orders = (this.activitiesData?.activities || []).map(a => Number(a.order)).filter(Number.isFinite);
        orderInput.value = orders.length ? Math.min(99, Math.max(...orders) + 1) : 1;
      }
      if (delBtn) delBtn.style.display = 'none';
    }

    // Participating devices in power order (like web UI)
    const chkCont = document.getElementById('actDevicesCheckboxes');
    if (chkCont) {
      const partDevIds = (act?.deviceIds || act?.devices || []).map(String);
      chkCont.innerHTML = `
        <div id="actDevOrderedList" class="queue-list" style="min-height: 40px; max-height: 180px; margin-bottom: 6px;"></div>
        <div id="actAddDevControls" style="display: flex; gap: 6px; align-items: center; margin-top: 4px;">
          <select id="actAddDevSelect" class="form-control" style="flex: 1;"></select>
          <button type="button" id="actAddDevBtn" class="btn btn-xs btn-secondary">${t('add_device_btn')}</button>
        </div>
        <div class="muted mini" style="margin-top: 4px;">${t('act_start_stop_order_hint')}</div>
      `;

      const listWrap = document.getElementById('actDevOrderedList');
      const addControls = document.getElementById('actAddDevControls');
      const addSel = document.getElementById('actAddDevSelect');
      const addBtn = document.getElementById('actAddDevBtn');

      const refreshAddDevControls = () => {
        if (!addControls || !addSel) return;
        const currentDevIds = new Set(
          Array.from(listWrap.querySelectorAll('.act-dev-row')).map(r => String(r.dataset.devId))
        );
        const availableDevices = (this.inventory.devices || []).filter(
          d => !currentDevIds.has(String(d.id))
        );
        if (!availableDevices.length) {
          addControls.style.display = 'none';
          addSel.innerHTML = '';
        } else {
          addControls.style.display = 'flex';
          addSel.innerHTML = availableDevices.map(
            d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.model || d.id)}</option>`
          ).join('');
        }
      };

      const renderDevRow = (did) => {
        const placeholder = listWrap.querySelector('.no-devs-msg');
        if (placeholder) placeholder.remove();

        const d = (this.inventory.devices || []).find(x => String(x.id) === String(did));
        const name = d ? (d.name || d.model || d.id) : tf('device_n', { id: did });
        const devIconSvg = d ? getDeviceIconSvg(d.type, d.manufacturer, d.model, d.icon || d.Icon || '', 16) : '';
        const row = document.createElement('div');
        row.className = 'queue-row act-dev-row';
        row.dataset.devId = String(did);
        row.style.cssText = 'display:flex;align-items:center;gap:8px;padding:6px 8px;margin-bottom:4px;';
        row.innerHTML = `
          <span class="muted mini act-dev-num" style="min-width:24px;">#</span>
          <span style="display:inline-flex;align-items:center;margin-right:2px;">${devIconSvg}</span>
          <span style="flex:1;font-weight:600;font-size:13px;">${escapeHtml(name)}</span>
          <div style="display:flex;gap:4px;">
            <button type="button" class="btn btn-xs btn-ghost btn-dev-up" title="${t('power_on_earlier')}">↑</button>
            <button type="button" class="btn btn-xs btn-ghost btn-dev-down" title="${t('power_on_later')}">↓</button>
            <button type="button" class="btn btn-xs btn-danger btn-dev-del" title="${t('remove_device')}">✕</button>
          </div>
        `;
        row.querySelector('.btn-dev-up').addEventListener('click', () => {
          if (row.previousElementSibling) {
            listWrap.insertBefore(row, row.previousElementSibling);
            updateDevNums();
          }
        });
        row.querySelector('.btn-dev-down').addEventListener('click', () => {
          if (row.nextElementSibling) {
            listWrap.insertBefore(row.nextElementSibling, row);
            updateDevNums();
          }
        });
        row.querySelector('.btn-dev-del').addEventListener('click', () => {
          row.remove();
          updateDevNums();
          if (!listWrap.querySelectorAll('.act-dev-row').length) {
            listWrap.innerHTML = `<div class="muted mini no-devs-msg" style="padding: 8px;">${t('no_part_devices')}</div>`;
          }
          refreshAddDevControls();
        });
        listWrap.appendChild(row);
        updateDevNums();
      };

      const updateDevNums = () => {
        listWrap.querySelectorAll('.act-dev-row').forEach((r, idx) => {
          const num = r.querySelector('.act-dev-num');
          if (num) num.textContent = `#${idx + 1}`;
        });
      };

      if (!partDevIds.length) {
        listWrap.innerHTML = `<div class="muted mini no-devs-msg" style="padding: 8px;">${t('no_part_devices')}</div>`;
      } else {
        partDevIds.forEach(did => renderDevRow(did));
      }
      refreshAddDevControls();

      if (addBtn) {
        addBtn.addEventListener('click', () => {
          const val = addSel?.value;
          if (!val) return;
          const exists = Array.from(listWrap.querySelectorAll('.act-dev-row')).some(r => r.dataset.devId === String(val));
          if (exists) return alert(t("dev_already_in_order"));
          renderDevRow(val);
          refreshAddDevControls();
        });
      }
    }

    // Render Sequences
    let rawStart = act?.startSequence || [];
    let rawStop = act?.stopSequence || [];
    if (typeof rawStart === 'string') {
      rawStart = rawStart.split('\n').filter(Boolean).map(l => {
        const p = l.split('|');
        if (p[0] === 'Delay') return { type: 'Delay', deviceId: '0', command: '', delay: parseInt(p[3] || p[1], 10) || 1000 };
        if (p[0] === 'Switched' || p[0] === 'ActivitySwitched' || p[2] === 'Switched') return { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 };
        return { type: (p[0] && p[0] !== 'IRCommand') ? p[0] : 'Command', deviceId: p[1] || '0', command: p[2] || '', delay: 0 };
      });
    }
    if (typeof rawStop === 'string') {
      rawStop = rawStop.split('\n').filter(Boolean).map(l => {
        const p = l.split('|');
        if (p[0] === 'Delay') return { type: 'Delay', deviceId: '0', command: '', delay: parseInt(p[3] || p[1], 10) || 1000 };
        if (p[0] === 'Switched' || p[0] === 'ActivitySwitched' || p[2] === 'Switched') return { type: 'Switched', deviceId: '0', command: 'Switched', delay: 0 };
        return { type: (p[0] && p[0] !== 'IRCommand') ? p[0] : 'Command', deviceId: p[1] || '0', command: p[2] || '', delay: 0 };
      });
    }
    this.renderSequenceList('actStartStepsList', rawStart);
    this.renderSequenceList('actStopStepsList', rawStop);
  }

  renderSequenceList(containerId, steps = []) {
    const cont = document.getElementById(containerId);
    if (!cont) return;
    cont.innerHTML = '';
    if (!steps || !steps.length) {
      cont.innerHTML = `<div class="muted mini" style="padding: 8px;">${t('no_steps_configured')}</div>`;
      return;
    }
    steps.forEach((st, idx) => {
      let type = st.type || 'Command';
      const cName = st.command || '';
      if (type === 'Switched' || cName === 'Switched') {
        type = 'Switched';
      }
      this.addSequenceStep(containerId, type, st, idx);
    });
  }

  addSequenceStep(containerId, type = 'Command', initialData = null, index = -1) {
    const cont = document.getElementById(containerId);
    if (!cont) return;
    const placeholder = cont.querySelector('.muted');
    if (placeholder) placeholder.remove();

    const row = document.createElement('div');
    row.className = 'queue-row';
    if (isIfStep(initialData)) {
      this.addIfStepRow(cont, row, initialData);
      return;
    }
    // A fixed value (12.4) the editor does not show: kept while the step names the same command.
    // A device's own power step goes to that device whatever deviceId it stored ("0", or none):
    // its value is compared with the owner the row shows (stepDeviceChoice), taken now, as the
    // dialog clears powerSeqOwnerId when it closes
    const storedDev = POWER_STEP_LISTS.has(containerId) && this.powerSeqOwnerId
      ? String(this.powerSeqOwnerId)
      : String(initialData?.deviceId ?? '');
    if (initialData && initialData.value !== undefined && initialData.value !== null) {
      row.dataset.stepValue = JSON.stringify(initialData.value);
      row.dataset.valueDev = storedDev;
      row.dataset.valueCmd = String(initialData.command ?? '');
    }
    // What completes the step and what its failure does (4.6): kept in the same way
    const contract = stepContract(initialData);
    if (Object.keys(contract).length) {
      row.dataset.stepContract = JSON.stringify({ ...contract, type: initialData.type || type,
        deviceId: storedDev, command: String(initialData.command ?? '') });
    }
    const initCmd = initialData?.command || '';
    const initCmdId = initialData?.commandId || '';
    const isSwitchedExplicit = (type === 'Switched' || initCmd === 'Switched' || initialData?.type === 'Switched');
    const normType = isSwitchedExplicit ? 'Switched' : (type || 'Command');
    const isDelay = (normType === 'Delay');
    const isSwitched = (normType === 'Switched');

    const devices = this.inventory.devices || [];
    const { devId: initDevId, locked: devLocked } = stepDeviceChoice(containerId, initialData, devices, this.powerSeqOwnerId);
    const initDelay = initialData?.delay !== undefined ? initialData.delay : (isDelay ? 1000 : 0);
    // A Command step taps its key, or holds it for `hold` ms (at most 10 s, orchestrator.c)
    const initHold = Number(initialData?.hold) > 0 ? Number(initialData.hold) : 0;
    const isCmd = !isDelay && !isSwitched;

    row.innerHTML = `
      <div style="display: flex; flex-wrap: wrap; align-items: center; gap: 6px; flex: 1;">
        <select class="form-control step-type-select" style="width: 100px; font-size: 12px; padding: 4px 6px;">
          <option value="Command" ${(!isDelay && !isSwitched) ? 'selected' : ''}>${t('step_type_command')}</option>
          <option value="Delay" ${isDelay ? 'selected' : ''}>${t('step_type_delay')}</option>
          <option value="Switched" ${isSwitched ? 'selected' : ''}>${t('step_type_switched')}</option>
        </select>
        <select class="form-control step-dev-select" ${devLocked ? 'disabled' : ''} style="max-width: 130px; font-size: 12px; padding: 4px 6px; display: ${(!isDelay && !isSwitched) ? 'block' : 'none'};">
          ${devices.map(d => `<option value="${escapeHtml(d.id)}" ${String(d.id) === initDevId ? 'selected' : ''}>${escapeHtml(d.name || d.model || d.id)}</option>`).join('')}
        </select>
        <span class="step-dev-icon" style="display: ${(!isDelay && !isSwitched) ? 'inline-flex' : 'none'}; align-items: center;"></span>
        <select class="form-control step-cmd-select" style="flex: 1; min-width: 120px; font-size: 12px; padding: 4px 6px; display: ${(!isDelay && !isSwitched) ? 'block' : 'none'};"></select>
        <select class="form-control step-press-select" title="${t('step_press_mode')}" style="width: 90px; font-size: 12px; padding: 4px 6px; display: ${isCmd ? 'block' : 'none'};">
          <option value="tap" ${initHold ? '' : 'selected'}>${t('step_press_tap')}</option>
          <option value="hold" ${initHold ? 'selected' : ''}>${t('step_press_hold')}</option>
        </select>
        <div class="step-hold-wrap" style="display: ${(isCmd && initHold) ? 'inline-flex' : 'none'}; align-items: center; gap: 4px;">
          <input type="number" class="form-control step-hold-input" min="0.1" max="10" step="0.1" value="${initHold ? initHold / 1000 : 2}" style="width: 60px; font-size: 12px; padding: 4px 6px;">
          <span class="muted mini" style="font-size: 11px;">s</span>
        </div>
        <div class="step-delay-wrap" style="display: ${isDelay ? 'inline-flex' : 'none'}; align-items: center; gap: 4px;">
          <span class="muted mini" style="font-size: 11px;">${t('step_wait_label')}</span>
          <input type="number" class="form-control step-delay-input" min="50" max="60000" step="50" value="${initDelay > 0 ? initDelay : 1000}" style="width: 75px; font-size: 12px; padding: 4px 6px;">
          <span class="muted mini" style="font-size: 11px;">ms</span>
        </div>
        <div class="step-switched-wrap" style="display: ${isSwitched ? 'inline-flex' : 'none'}; align-items: center;">
          <span class="badge subtle mini" style="font-size: 11px; color: var(--accent);">${t('step_switched_badge')}</span>
        </div>
      </div>
      ${stepButtonsHtml()}
    `;

    const typeSel = row.querySelector('.step-type-select');
    const devSel = row.querySelector('.step-dev-select');
    const cmdSel = row.querySelector('.step-cmd-select');
    const devIconSpan = row.querySelector('.step-dev-icon');
    const delayWrap = row.querySelector('.step-delay-wrap');
    const delayInp = row.querySelector('.step-delay-input');
    const switchedWrap = row.querySelector('.step-switched-wrap');
    const pressSel = row.querySelector('.step-press-select');
    const holdWrap = row.querySelector('.step-hold-wrap');
    pressSel.addEventListener('change', () => {
      holdWrap.style.display = pressSel.value === 'hold' ? 'inline-flex' : 'none';
    });

    const updateCmdsForDev = () => {
      const selectedId = devSel.value;
      const curD = devices.find(x => String(x.id) === String(selectedId));
      if (devIconSpan) {
        devIconSpan.innerHTML = curD ? getDeviceIconSvg(curD.type, curD.manufacturer, curD.model, curD.icon || curD.Icon || '', 14) : '';
      }
      const cmds = this.deviceCommandsMap[selectedId] || [];
      cmdSel.innerHTML = '';
      if (!cmds.length) {
        cmdSel.innerHTML = `<option value="">${t('no_commands_paren')}</option>`;
      } else {
        const counts = {};
        cmds.forEach(c => { const k = String(c.name || c).toLowerCase(); counts[k] = (counts[k] || 0) + 1; });
        const hasIdMatch = Boolean(initCmdId && cmds.some(c => (c.id || '') === initCmdId));
        let matched = false;
        cmds.forEach(c => {
          const cName = c.name || c;
          const cId = c.id || '';
          const cTr = c.transport || '';
          const dup = counts[String(cName).toLowerCase()] > 1;
          const badge = cTr === 'plugin' && c.plugin ? c.plugin : (cTr ? cTr.toUpperCase() : '');
          const opt = document.createElement('option');
          opt.value = cName;
          if (cId) opt.dataset.cmdId = cId;
          if (cTr) opt.dataset.tr = cTr;
          if (c.plugin) opt.dataset.plug = c.plugin;
          opt.textContent = (dup && badge) ? `${cName} [${badge}]` : cName;
          if (!matched && (hasIdMatch ? cId === initCmdId : cName === initCmd)) {
            opt.selected = true;
            matched = true;
          }
          cmdSel.appendChild(opt);
        });
      }
      if (initCmd && !Array.from(cmdSel.options).some(o => o.value === initCmd)) {
        const customOpt = document.createElement('option');
        customOpt.value = initCmd;
        customOpt.textContent = initCmd;
        customOpt.selected = true;
        cmdSel.prepend(customOpt);
      }
    };

    typeSel.addEventListener('change', () => {
      const val = typeSel.value;
      const isD = (val === 'Delay');
      const isS = (val === 'Switched');
      devSel.style.display = (!isD && !isS) ? 'block' : 'none';
      if (devIconSpan) devIconSpan.style.display = (!isD && !isS) ? 'inline-flex' : 'none';
      cmdSel.style.display = (!isD && !isS) ? 'block' : 'none';
      pressSel.style.display = (!isD && !isS) ? 'block' : 'none';
      holdWrap.style.display = (!isD && !isS && pressSel.value === 'hold') ? 'inline-flex' : 'none';
      delayWrap.style.display = isD ? 'inline-flex' : 'none';
      switchedWrap.style.display = isS ? 'inline-flex' : 'none';
      if (isD && delayInp && parseInt(delayInp.value, 10) <= 0) {
        delayInp.value = '1000';
      }
    });

    devSel.addEventListener('change', () => {
      updateCmdsForDev();
    });

    updateCmdsForDev();

    this.bindStepButtons(cont, row);
    cont.appendChild(row);
  }

  // An If step (4.6c): a line to move or delete; the save sends it back as it came
  addIfStepRow(cont, row, step) {
    row.dataset.ifStep = JSON.stringify(step);
    row.innerHTML = `
      <div style="display: flex; flex-wrap: wrap; align-items: center; gap: 6px; flex: 1;">
        <span class="badge subtle mini" style="font-size: 11px; color: var(--accent);">${t('step_type_if')}</span>
        <span class="muted mini" style="font-size: 11px;">${t('step_if_note')} ${t('step_if_locked')}</span>
      </div>
      ${stepButtonsHtml()}
    `;
    this.bindStepButtons(cont, row);
    cont.appendChild(row);
  }

  bindStepButtons(cont, row) {
    row.querySelector('.btn-step-up').addEventListener('click', () => {
      if (row.previousElementSibling) cont.insertBefore(row, row.previousElementSibling);
    });
    row.querySelector('.btn-step-down').addEventListener('click', () => {
      if (row.nextElementSibling) cont.insertBefore(row.nextElementSibling, row);
    });
    row.querySelector('.btn-step-del').addEventListener('click', () => {
      row.remove();
      if (!cont.children.length) cont.innerHTML = `<div class="muted mini" style="padding: 8px;">${t('no_steps_configured')}</div>`;
    });
  }

  serializeSequence(containerId) {
    const cont = document.getElementById(containerId);
    if (!cont) return [];
    const steps = [];
    cont.querySelectorAll('.queue-row').forEach(row => {
      if (row.dataset?.ifStep !== undefined) {
        steps.push(JSON.parse(row.dataset.ifStep));
        return;
      }
      const typeSel = row.querySelector('.step-type-select');
      const devSel = row.querySelector('.step-dev-select');
      const cmdSel = row.querySelector('.step-cmd-select');
      const delayInp = row.querySelector('.step-delay-input');
      const pressSel = row.querySelector('.step-press-select');
      const holdInp = row.querySelector('.step-hold-input');

      const val = typeSel ? typeSel.value : 'Command';
      const contract = row.dataset?.stepContract !== undefined ? JSON.parse(row.dataset.stepContract) : null;
      if (val === 'Switched') {
        steps.push({
          type: 'Switched',
          deviceId: '0',
          command: 'Switched',
          delay: 0
        });
      } else if (val === 'Delay') {
        const delay = parseInt(delayInp?.value, 10) || 1000;
        steps.push({
          type: 'Delay',
          deviceId: '0',
          command: '',
          delay: delay > 0 ? delay : 1000,
          ...keptContract(contract, 'Delay')
        });
      } else {
        const did = devSel?.value || '';
        const cmd = cmdSel?.value || '';
        if (did && cmd) {
          const selOpt = cmdSel?.selectedOptions?.[0] || cmdSel?.options?.[cmdSel.selectedIndex];
          const cmdId = selOpt?.dataset?.cmdId || '';
          const cmdTr = selOpt?.dataset?.tr || '';
          const cmdPlug = selOpt?.dataset?.plug || '';
          const step = {
            type: 'Command',
            deviceId: String(did),
            command: String(cmd),
            ...(cmdId ? { commandId: String(cmdId) } : {}),
            ...(cmdTr ? { transport: String(cmdTr) } : {}),
            ...(cmdPlug ? { plugin: String(cmdPlug) } : {}),
            ...(row.dataset?.stepValue !== undefined
              ? keptValue({ deviceId: row.dataset.valueDev, command: row.dataset.valueCmd,
                value: JSON.parse(row.dataset.stepValue) }, did, cmd)
              : {}),
            ...keptContract(contract, 'Command', did, cmd),
            delay: 0
          };
          if (pressSel?.value === 'hold') {
            const secs = parseFloat(holdInp?.value);
            const ms = Math.round((secs > 0 ? secs : 2) * 1000);
            step.hold = Math.min(Math.max(ms, 100), 10000);
          }
          steps.push(step);
        }
      }
    });
    return steps;
  }

  async testLiveSequence(containerId) {
    const steps = this.serializeSequence(containerId);
    if (!steps.length) return alert(t("no_steps_to_test"));
    try {
      await this.client.testActivitySequence(steps);
      alert(t("seq_test_sent"));
    } catch (err) {
      alert(t('test_failed', 'Test failed: ') + err.message);
    }
  }

  async saveCurrentActivity() {
    const id = document.getElementById('actEditId')?.value;
    const name = document.getElementById('actEditName')?.value.trim();
    const type = document.getElementById('actEditType')?.value;
    const orderRaw = document.getElementById('actEditOrder')?.value;
    // An emptied field sends no order: the Hub keeps the stored one (a new activity goes last)
    const order = (orderRaw !== '' && Number.isFinite(Number(orderRaw))) ? Number(orderRaw) : undefined;
    const statusEl = document.getElementById('actEditorStatus');

    if (!name) return alert(t("act_name_required"));

    const listWrap = document.getElementById('actDevOrderedList');
    const deviceIds = listWrap
      ? Array.from(listWrap.querySelectorAll('.act-dev-row')).map(r => r.dataset.devId).filter(Boolean)
      : [];

    const startSeq = this.serializeSequence('actStartStepsList');
    const stopSeq = this.serializeSequence('actStopStepsList');

    const icon = document.getElementById('actEditIcon')?.value || 'generic.png';

    const actObj = {
      id: id || '',
      name,
      type: type || 'Custom',
      icon,
      order: order,
      deviceIds,
      startSequence: startSeq,
      stopSequence: stopSeq
    };

    try {
      if (statusEl) statusEl.textContent = t('saving_activity');
      await this.client.saveActivity(actObj);
      if (statusEl) statusEl.textContent = t('saved_successfully');
      document.getElementById('actEditorBox').style.display = 'none';
      await this.refreshData();
      await this.loadActivitiesView();
    } catch (err) {
      if (statusEl) statusEl.textContent = tf('error_msg', { error: err.message });
    }
  }

  async deleteCurrentActivity() {
    const id = document.getElementById('actEditId')?.value;
    if (!id || String(id) === '-1') return alert(t("cannot_delete_act"));
    if (!await showConfirm(t('delete_activity_confirm', 'Are you sure you want to delete this activity?'), { title: t('delete_activity', 'Delete Activity'), okText: t('delete', 'Delete') })) return;
    try {
      await this.client.deleteActivity(id);
      document.getElementById('actEditorBox').style.display = 'none';
      await this.refreshData();
      await this.loadActivitiesView();
    } catch (err) {
      alert(t('delete_failed', 'Delete failed: ') + err.message);
    }
  }

}
