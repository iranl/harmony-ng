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
import { t, setLanguage, getInitialLanguage, tf, tfHtml } from '../i18n.js';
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
import { HarmonyAppActivitiesState } from './app_activities_state.js';

export class HarmonyAppActivitiesView extends HarmonyAppActivitiesState {
  async renderActivityRemote() {
    const cont = document.getElementById('activityRemoteContainer');
    if (!cont) return;

    if (!this.activeHub || !this.activeHub.host) {
      cont.innerHTML = `
        <div class="card" style="text-align: center; padding: 36px 16px;">
          <div style="font-size: 36px; margin-bottom: 8px;">🔍</div>
          <h3 style="font-size: 16px; margin-bottom: 8px;">${t('no_hub_configured', 'No Harmony Hub Configured')}</h3>
          <p class="muted" style="font-size: 13px; margin-bottom: 16px;">${t('scan_network_or_add_hub')}</p>
          <div style="display: flex; gap: 8px; justify-content: center;">
            <button type="button" class="btn btn-sm btn-primary" onclick="window.harmonyApp && window.harmonyApp.scanNetwork(true)">${t('scan_network_btn', 'Scan Network')}</button>
            <button type="button" class="btn btn-sm btn-secondary" onclick="window.harmonyApp && window.harmonyApp.switchTab('hubs')">${t('manage_hubs_btn', 'Manage Hubs')}</button>
          </div>
        </div>
      `;
      return;
    }

    if (!this.isHubOnline) {
      cont.innerHTML = `
        <div class="card" style="text-align: center; padding: 36px 16px;">
          <div style="font-size: 36px; margin-bottom: 8px;">📡</div>
          <h3 style="font-size: 16px; margin-bottom: 8px; color: var(--danger);">${t('hub_conn_lost', 'Hub Connection Lost')}</h3>
          <p class="muted" style="font-size: 13px; margin-bottom: 16px;">${t('cannot_reach_hub', 'Cannot reach hub. Reconnecting...')}</p>
          <button type="button" class="btn btn-sm btn-primary" onclick="window.harmonyApp && window.harmonyApp.pollHubHealth(true)">${t('retry_connection', 'Retry Connection')}</button>
        </div>
      `;
      return;
    }

    const curId = String(this.activitiesData.currentId || '-1');
    const curName = (this.activitiesData.currentName || '').toLowerCase().replace(/[\s_-]/g, '');
    const isOff = curId === '-1' || curId === '0' || !curId || curName === 'poweroff';

    const curAct = !isOff ? (this.activitiesData.activities || []).find(a => String(a.id) === curId) : null;

    if (isOff || !curAct) {
      const realActs = (this.activitiesData.activities || []).filter(a => {
        const idStr = String(a.id || '');
        const nameStr = (a.name || a.label || '').toLowerCase().replace(/[\s_-]/g, '');
        return idStr !== '-1' && idStr !== '-1.0' && a.id !== -1 && nameStr !== 'poweroff';
      });

      const card = document.createElement('div');
      card.className = 'card idle-activities';
      const heading = document.createElement('h3');
      heading.textContent = t('status_standby');
      card.appendChild(heading);

      if (!realActs.length) {
        // Say there are none only when the list was read. After a failed load the heading stands
        // alone: a sign-in failure opens the dialog and a lost Hub gets its own card, but one
        // other failure (a 500, a timeout) says nothing until the next read.
        if (this.activitiesRead) {
          const empty = document.createElement('p');
          empty.className = 'muted';
          empty.textContent = t('no_activities_found');
          card.appendChild(empty);
        }
      } else {
        const grid = document.createElement('div');
        grid.className = 'idle-activity-grid';
        for (const a of realActs) {
          const name = a.name || a.label;
          const button = document.createElement('button');
          button.type = 'button';
          button.className = 'btn btn-start-act-idle';
          button.dataset.actId = String(a.id);
          button.setAttribute('aria-label', tf('start_activity_name', { name }));

          const icon = document.createElement('span');
          icon.setAttribute('aria-hidden', 'true');
          icon.innerHTML = getActivityIconSvg(a.icon, a.type, 24);
          const label = document.createElement('span');
          label.textContent = name;
          button.append(icon, label);
          button.addEventListener('click', () => this.startActivity(button.dataset.actId));
          grid.appendChild(button);
        }
        card.appendChild(grid);
      }
      cont.replaceChildren(card);
      return;
    }

    await this.remoteEngine.render(cont, {
      scope: 'activity',
      target: curAct,
      iconSvg: getActivityIconSvg(curAct.icon, curAct.type, 18),
      availableDevices: this.inventory.devices || [],
      commandsMap: this.deviceCommandsMap,
      onSendCommand: async (devId, cmd, action, opts = {}) => {
        await this.client.sendCommand(devId, cmd, action, { live: true, ...opts });
      }
    });
  }

  /* -------------------------------------------------------------
   * 2. Dashboard View
   * ------------------------------------------------------------- */
  async loadDashboard() {
    const fwEl = document.getElementById('dashFirmwareVal');
    const utEl = document.getElementById('dashUptimeVal');
    const mqBadge = document.getElementById('dashMqttBadge');
    const mqDet = document.getElementById('dashMqttDetail');
    const invVal = document.getElementById('dashInventoryVal');
    const cmdVal = document.getElementById('dashCommandsVal');
    const actName = document.getElementById('dashActiveActName');
    const actDet = document.getElementById('dashActiveActDetail');

    if (actName) actName.textContent = this.activitiesData.currentName || 'PowerOff';
    if (actDet) actDet.textContent = tf('id_value', { id: this.activitiesData.currentId || '-1' });

    const devs = this.inventory.devices || [];
    let totalCmds = 0;
    devs.forEach(d => { totalCmds += (d.commands || []).length; });
    if (invVal) invVal.textContent = tf('count_devices', { count: devs.length });
    if (cmdVal) cmdVal.textContent = tf('count_commands', { count: totalCmds });

    try {
      const mq = await this.client.getMqttStatus();
      if (mqBadge) {
        mqBadge.className = `badge ${mq.connected ? 'ok' : 'bad'}`;
        mqBadge.textContent = mq.connected ? t('connected') : t('disconnected');
      }
      const ovMqBadge = document.getElementById('overviewMqttBadge');
      if (ovMqBadge) {
        ovMqBadge.className = `badge ${mq.connected ? 'ok' : 'bad'}`;
        ovMqBadge.textContent = mq.connected ? t('connected') : t('disconnected');
      }
      if (mqDet) mqDet.textContent = mq.broker ? `${mq.broker}:${mq.port}` : (mq.enabled ? t('mqtt_bridge_enabled') : t('mqtt_bridge_disabled'));
      const dashMqPrev = document.getElementById('dashMqttBrokerPreview');
      if (dashMqPrev) {
        dashMqPrev.textContent = mq.broker ? `${mq.broker}:${mq.port || 1883}` : (mq.enabled ? t('enabled_no_host') : t('disabled'));
      }
      const hIn = document.getElementById('ovMqttHost');
      const pIn = document.getElementById('ovMqttPort');
      const tIn = document.getElementById('ovMqttTopic');
      if (hIn && mq.broker && !hIn.value) hIn.value = mq.broker;
      if (pIn && mq.port && !pIn.value) pIn.value = mq.port;
      if (tIn && mq.baseTopic && !tIn.value) tIn.value = mq.baseTopic;
    } catch { }

    try {
      const net = await this.client.getNetworkStatus().catch(() => null);
      if (net) {
        const ovIp = document.getElementById('ovIpVal');
        if (ovIp && net.ip) ovIp.textContent = net.ip;
        const ovDetail = document.getElementById('ovNetDetail');
        if (ovDetail) {
          ovDetail.textContent = `${net.active_interface || 'ath0'} (${net.connection_type || 'Wi-Fi'})`;
        }
      }
    } catch { }

    try {
      const status = await this.client.request('/api/status').catch(() => null);
      if (fwEl) fwEl.textContent = (status && status.firmware) || '-';
      if (status && status.uptime_sec !== undefined) {
        const sec = Number(status.uptime_sec) || 0;
        const days = Math.floor(sec / 86400);
        const hours = Math.floor((sec % 86400) / 3600);
        const mins = Math.floor((sec % 3600) / 60);
        let uptStr = '';
        if (days > 0) uptStr += `${days}d `;
        if (hours > 0 || days > 0) uptStr += `${hours}h `;
        uptStr += `${mins}m`;
        if (utEl) utEl.textContent = uptStr || `${sec}s`;
      } else if (utEl) {
        utEl.textContent = t('online');
      }
    } catch { }

    try {
      const disk = await this.client.getSystemDisk();
      const flVal = document.getElementById('dashFlashVal');
      const flDet = document.getElementById('dashFlashDetail');
      const hasCache = (disk.cacheTotalMb && disk.cacheTotalMb !== '0.0') || (disk.cacheFreeMb && disk.cacheFreeMb !== '0.0');
      if (flVal) {
        flVal.textContent = tf('disk_mb_free_caps', { mb: (hasCache && disk.totalCombinedFreeMb) ? disk.totalCombinedFreeMb : (disk.freeMb || '2.0') });
      }
      if (flDet) {
        if (hasCache) {
          flDet.textContent = tf('disk_data_cache_short', { data_free: disk.freeMb, data_total: disk.totalMb, cache_free: disk.cacheFreeMb, cache_total: disk.cacheTotalMb });
        } else {
          flDet.textContent = tf('disk_used_total', { used: disk.usedMb || '3.0', total: disk.totalMb || '5.0' });
        }
      }
      const ovDisk = document.getElementById('ovDiskVal');
      if (ovDisk) {
        if (hasCache) {
          ovDisk.textContent = tf('disk_data_cache_free', { data_free: disk.freeMb, cache_free: disk.cacheFreeMb });
        } else {
          ovDisk.textContent = tf('disk_mb_free', { mb: disk.freeMb || '2.0' });
        }
      }
    } catch { }

    let svcs = null;
    try {
      svcs = await this.client.getServices().catch(() => null);
    } catch { }

    try {
      const rfBadge = document.getElementById('dashRemoteBadge');
      if (rfBadge) {
        if (svcs && svcs.rf_enabled === false) {
          rfBadge.className = 'badge bad';
          rfBadge.textContent = t('rf_disabled_badge');
        } else {
          const rf = await this.client.getRfStatus().catch(() => null);
          if (rf) {
            rfBadge.className = `badge ${rf.paired ? 'ok' : 'subtle'}`;
            rfBadge.textContent = rf.paired ? t('rf_paired_badge') : (rf.pairing_active ? t('rf_pairing_badge') : t('rf_ready_badge'));
          } else {
            rfBadge.className = 'badge subtle';
            rfBadge.textContent = t('rf_ready_badge');
          }
        }
      }
    } catch { }

    try {
      const btBadge = document.getElementById('dashBtRemoteBadge');
      const hostBadge = document.getElementById('dashBtHostBadge');
      const kbBadge = document.getElementById('dashBtKbBadge');
      if (svcs && svcs.bt_enabled === false) {
        if (btBadge) { btBadge.className = 'badge bad'; btBadge.textContent = t('bt_disabled_badge'); }
        if (hostBadge) { hostBadge.className = 'badge bad'; hostBadge.textContent = t('bt_disabled_badge'); }
        if (kbBadge) { kbBadge.className = 'badge bad'; kbBadge.textContent = t('bt_disabled_badge'); }
      } else {
        const bt = await this.client.getBtRemotePairStatus().catch(() => null);
        if (btBadge && bt) {
          btBadge.className = `badge ${bt.paired ? 'ok' : 'subtle'}`;
          btBadge.textContent = bt.paired ? t('ble_paired_badge') : t('ble_remote_badge');
        }
        const btHost = await this.client.request('/api/bt-status').catch(() => null);
        if (hostBadge && btHost) {
          hostBadge.className = `badge ${btHost.connected ? 'ok' : 'subtle'}`;
          hostBadge.textContent = btHost.connected ? t('connected') : t('hid_ready_badge');
        }
        if (kbBadge) {
          kbBadge.className = `badge ${btHost && btHost.connected ? 'ok' : 'subtle'}`;
          kbBadge.textContent = btHost && btHost.connected ? t('ready') : t('virtual_kb_badge');
        }
      }
    } catch { }

    try {
      const upBadge = document.getElementById('dashUpdateBadge');
      const upDetail = document.getElementById('dashUpdateDetail');
      if (upDetail) {
        upDetail.textContent = `v${this.appVersion || APP_VERSION}`;
      }
      if (upBadge) {
        if (this.hasUpdate) {
          upBadge.className = 'badge warn';
          upBadge.textContent = t('update_available_badge');
        } else {
          upBadge.className = 'badge ok';
          upBadge.textContent = t('up_to_date');
        }
      }
    } catch { }
  }

  /* -------------------------------------------------------------
   * 3. Activities Manager View
   * ------------------------------------------------------------- */
  async loadActivitiesView() {
    await this.refreshActivityState();
    const curNameEl = document.getElementById('actCurrentName');
    const curMetaEl = document.getElementById('actCurrentMeta');
    const badgeEl = document.getElementById('actCurrentStatusBadge');

    if (curNameEl) curNameEl.textContent = this.activitiesData.currentName || 'PowerOff';
    if (curMetaEl) curMetaEl.textContent = tf('activity_id_value', { id: this.activitiesData.currentId || '-1' });
    if (badgeEl) {
      badgeEl.className = `badge ${this.activitiesData.isTransitioning ? 'warn' : 'ok'}`;
      badgeEl.textContent = this.activitiesData.isTransitioning ? t('switching') : t('idle');
    }

    const grid = document.getElementById('actGrid');
    if (!grid) return;

    // Include PowerOff as distinct editable activity
    const acts = [...(this.activitiesData.activities || [])];
    const hasPowerOff = acts.some(a => String(a.id) === '-1' || (a.name || '').toLowerCase() === 'poweroff');
    if (!hasPowerOff) {
      acts.unshift({
        id: '-1',
        name: 'PowerOff',
        type: 'PowerOff',
        label: 'PowerOff',
        startSequence: [],
        stopSequence: [],
        deviceIds: []
      });
    }

    if (!acts.length) {
      grid.innerHTML = `<div class="muted">${t('no_activities_found')}</div>`;
      return;
    }

    grid.innerHTML = acts.map(a => {
      const devIds = a.deviceIds || [];
      const devObjs = devIds.map(did => {
        const d = (this.inventory.devices || []).find(x => String(x.id) === String(did));
        return {
          id: did,
          name: d ? (d.name || d.model || did) : did,
          iconSvg: d ? getDeviceIconSvg(d.type, d.manufacturer, d.model, d.icon || d.Icon || '', 12) : ''
        };
      });
      const startCount = (a.startSequence || []).length;
      const stopCount = (a.stopSequence || []).length;
      const isPowerOff = String(a.id) === '-1' || (a.name || '').toLowerCase() === 'poweroff';
      const isRunning = isPowerOff ?
        (String(this.activitiesData.currentId) === '-1' || !this.activitiesData.currentId) :
        (String(a.id) === String(this.activitiesData.currentId));
      const statusBadgeText = isPowerOff ? (isRunning ? t('front_led_off') : t('status_standby')) : (isRunning ? t('active_lc') : t('status_configured'));
      return `
        <div class="card" style="display: flex; flex-direction: column; justify-content: space-between; gap: 10px;">
          <div>
            <div style="display: flex; justify-content: space-between; align-items: flex-start; margin-bottom: 6px;">
              <strong style="font-size: 15px; display: inline-flex; align-items: center; gap: 6px;">${getActivityIconSvg(a.icon, a.type, 18)}${escapeHtml(a.name || a.label)}</strong>
              <span class="badge ${isRunning ? 'ok' : ''}">${statusBadgeText}</span>
            </div>
            <div class="muted mini" style="margin-bottom: 8px;">${tfHtml('act_card_counts', { start: startCount, stop: stopCount, devices: devIds.length })}</div>
            <div style="display: flex; flex-wrap: wrap; gap: 4px; margin-bottom: 8px;">
              ${devObjs.map(d => `<span style="background:var(--bg-btn); font-size:11px; padding:2px 8px; border-radius:4px; border:1px solid var(--border); display:inline-flex; align-items:center; gap:4px;">${d.iconSvg}<span>${escapeHtml(d.name)}</span></span>`).join('')}
            </div>
          </div>
          <div style="display: flex; gap: 6px; margin-top: 6px;">
            <button type="button" class="btn btn-xs ${isPowerOff ? 'btn-danger' : (isRunning ? 'btn-ghost' : 'btn-primary')} btn-act-run" data-id="${a.id}" style="flex: 1;">${isRunning ? (isPowerOff ? t('powered_off') : t('active_lc')) : (isPowerOff ? t('turn_off_btn') : t('run_btn'))}</button>
            <button type="button" class="btn btn-xs btn-secondary btn-act-edit" data-id="${a.id}" style="flex: 1;">${t('edit_and_steps')}</button>
            <button type="button" class="btn btn-xs btn-secondary btn-act-icon" data-id="${a.id}" title="${t('change_icon')}" style="padding: 0 8px;">🎨</button>
          </div>
        </div>
      `;
    }).join('');

    grid.querySelectorAll('.btn-act-run').forEach(b => {
      b.addEventListener('click', async () => {
        const id = b.getAttribute('data-id');
        if (id === '-1') {
          await this.stopCurrentActivity();
        } else {
          await this.startActivity(id);
        }
      });
    });

    grid.querySelectorAll('.btn-act-edit').forEach(b => {
      b.addEventListener('click', () => {
        const id = b.getAttribute('data-id');
        const act = acts.find(x => String(x.id) === String(id));
        this.openActivityEditor(act);
      });
    });

    grid.querySelectorAll('.btn-act-icon').forEach(b => {
      b.addEventListener('click', () => {
        const id = b.getAttribute('data-id');
        const act = acts.find(x => String(x.id) === String(id));
        if (!act) return;
        this.openIconPicker(async (selectedIcon) => {
          act.icon = selectedIcon;
          try {
            await this.client.saveActivity({ ...act, icon: selectedIcon });
            showToast(tf('updated_icon_for', { name: act.name }, 'Updated icon for "{name}"'), 'success');
            await this.refreshData();
            await this.loadActivitiesView();
          } catch (e) {
            showToast(t("fail_update_act") + e.message, 'error');
          }
        }, null, null, { type: 'activity', id: act.id });
      });
    });

    // Populate transition simulator dropdowns
    const fromSel = document.getElementById('previewFromAct');
    const toSel = document.getElementById('previewToAct');
    if (fromSel && toSel) {
      const opts = acts.map(a => `<option value="${escapeHtml(a.id)}">${escapeHtml(a.name || a.label)}</option>`).join('');
      fromSel.innerHTML = `<option value="-1">PowerOff</option>${opts}`;
      toSel.innerHTML = `${opts}<option value="-1">PowerOff</option>`;
    }

    this.applyRoleRestrictions();
  }

}
