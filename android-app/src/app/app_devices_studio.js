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
import { deviceInputs, inputsReadOnly, renderInputRows, readInputRows, followCommandRenames, macroCommandNames } from './device_inputs.js';
import { mqttCommandTopic } from './mqtt_topic.js';
import { pluginFieldIsBoolean, configFlagOn, pluginDefaultCommand, pluginCombinedCommand, pluginPresetRequest, pluginSelectableCommands, irAltBadgeHtml } from './plugin_fields.js';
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
import { HarmonyAppActivitiesSim } from './app_activities_sim.js';
import {
  fetchTemplateIndex,
  fetchTemplate,
  templateTransports,
  setupFields,
  badSetupFields,
  uniqueDeviceName,
  setupValues,
  missingSetupFields,
  buildDeviceFromTemplate
} from '../device_templates.js';

// category and desc are the English texts; categoryKey and descKey translate them when shown
export const BT_STANDARD_KEY_PRESETS = [
  {
    category: 'Navigation & Core',
    categoryKey: 'btkey_cat_navigation',
    keys: [
      { name: 'Select', code: 'HID:07:0028', desc: 'Enter / OK', descKey: 'btkey_desc_enter_ok' },
      { name: 'DirectionUp', code: 'HID:07:0052', desc: 'Up Arrow', descKey: 'btkey_desc_up' },
      { name: 'DirectionDown', code: 'HID:07:0051', desc: 'Down Arrow', descKey: 'btkey_desc_down' },
      { name: 'DirectionLeft', code: 'HID:07:0050', desc: 'Left Arrow', descKey: 'btkey_desc_left' },
      { name: 'DirectionRight', code: 'HID:07:004F', desc: 'Right Arrow', descKey: 'btkey_desc_right' },
      { name: 'Back', code: 'HID:0C:0224', desc: 'Android / Apple Return', descKey: 'btkey_desc_back' },
      { name: 'Home', code: 'HID:0C:0223', desc: 'AC Home Screen', descKey: 'btkey_desc_home' },
      { name: 'Menu', code: 'HID:0C:0040', desc: 'Context / App Menu', descKey: 'btkey_desc_menu' },
      { name: 'Escape', code: 'HID:07:0029', desc: 'Cancel / Exit', descKey: 'btkey_desc_escape' },
      { name: 'PowerToggle', code: 'HID:0C:0030', desc: 'Power On / Standby', descKey: 'btkey_desc_power' },
      { name: 'Search', code: 'HID:0C:0221', desc: 'Voice Search / Assistant', descKey: 'btkey_desc_search' },
      { name: 'Tab', code: 'HID:07:002B', desc: 'Tab Key', descKey: 'btkey_desc_tab' },
      { name: 'Space', code: 'HID:07:002C', desc: 'Spacebar', descKey: 'btkey_desc_space' },
      { name: 'Backspace', code: 'HID:07:002A', desc: 'Backspace', descKey: 'btkey_desc_backspace' }
    ]
  },
  {
    category: 'Media & Playback',
    categoryKey: 'btkey_cat_media',
    keys: [
      { name: 'Play', code: 'HID:0C:00B0', desc: 'Play', descKey: 'play' },
      { name: 'Pause', code: 'HID:0C:00B1', desc: 'Pause', descKey: 'pause' },
      { name: 'PlayPause', code: 'HID:0C:00CD', desc: 'Play / Pause Toggle', descKey: 'btkey_desc_playpause' },
      { name: 'Stop', code: 'HID:0C:00B7', desc: 'Stop Playback', descKey: 'btkey_desc_stop' },
      { name: 'NextTrack', code: 'HID:0C:00B5', desc: 'Skip Forward', descKey: 'btkey_desc_next' },
      { name: 'PreviousTrack', code: 'HID:0C:00B6', desc: 'Skip Backward', descKey: 'btkey_desc_prev' },
      { name: 'FastForward', code: 'HID:0C:00B3', desc: 'Fast Forward', descKey: 'btkey_desc_ff' },
      { name: 'Rewind', code: 'HID:0C:00B4', desc: 'Scan Backward', descKey: 'btkey_desc_rewind' }
    ]
  },
  {
    category: 'Audio & Volume',
    categoryKey: 'btkey_cat_audio',
    keys: [
      { name: 'VolumeUp', code: 'HID:0C:00E9', desc: 'Volume +', descKey: 'btkey_desc_vol_up' },
      { name: 'VolumeDown', code: 'HID:0C:00EA', desc: 'Volume -', descKey: 'btkey_desc_vol_down' },
      { name: 'Mute', code: 'HID:0C:00E2', desc: 'Mute Audio', descKey: 'btkey_desc_mute' }
    ]
  },
  {
    category: 'TV & Guide',
    categoryKey: 'btkey_cat_tv_guide',
    keys: [
      { name: 'ChannelUp', code: 'HID:0C:009C', desc: 'Channel Up', descKey: 'btn_channel_up' },
      { name: 'ChannelDown', code: 'HID:0C:009D', desc: 'Channel Down', descKey: 'btn_channel_down' },
      { name: 'Info', code: 'HID:0C:008D', desc: 'Program Guide / Info', descKey: 'btkey_desc_info' },
      { name: 'PageUp', code: 'HID:07:004B', desc: 'Page Up', descKey: 'btn_page_up' },
      { name: 'PageDown', code: 'HID:07:004E', desc: 'Page Down', descKey: 'btn_page_down' },
      { name: 'ContextMenu', code: 'HID:07:0065', desc: 'Application Context Menu', descKey: 'btkey_desc_context_menu' }
    ]
  },
  {
    category: 'Numeric Keypad',
    categoryKey: 'btkey_cat_numeric',
    keys: [
      { name: 'Number0', code: 'HID:07:0027', desc: '0' },
      { name: 'Number1', code: 'HID:07:001E', desc: '1' },
      { name: 'Number2', code: 'HID:07:001F', desc: '2' },
      { name: 'Number3', code: 'HID:07:0020', desc: '3' },
      { name: 'Number4', code: 'HID:07:0021', desc: '4' },
      { name: 'Number5', code: 'HID:07:0022', desc: '5' },
      { name: 'Number6', code: 'HID:07:0023', desc: '6' },
      { name: 'Number7', code: 'HID:07:0024', desc: '7' },
      { name: 'Number8', code: 'HID:07:0025', desc: '8' },
      { name: 'Number9', code: 'HID:07:0026', desc: '9' }
    ]
  },
  {
    // a host paired with the PS3 profile (BD Remote Control); the keys above are translated for it
    category: 'PlayStation 3 (BD Remote)',
    categoryKey: 'btkey_cat_ps3',
    // hub_btstack drops these codes for any other host (only its log says so)
    note: 'Only for a host paired as PlayStation 3: another host gets nothing for these keys.',
    noteKey: 'btkey_cat_ps3_note',
    keys: [
      { name: 'PS', code: 'PS3:43', desc: 'PS button (also wakes the PS3)' },
      { name: 'Triangle', code: 'PS3:5C', desc: 'Triangle (options)' },
      { name: 'Circle', code: 'PS3:5D', desc: 'Circle (back)' },
      { name: 'Cross', code: 'PS3:5E', desc: 'Cross (confirm)' },
      { name: 'Square', code: 'PS3:5F', desc: 'Square' },
      { name: 'Start', code: 'PS3:53', desc: 'Start' },
      { name: 'SelectButton', code: 'PS3:50', desc: 'Select' },
      { name: 'L1', code: 'PS3:5A', desc: 'L1' },
      { name: 'R1', code: 'PS3:5B', desc: 'R1' },
      { name: 'L2', code: 'PS3:58', desc: 'L2' },
      { name: 'R2', code: 'PS3:59', desc: 'R2' },
      { name: 'TopMenu', code: 'PS3:1A', desc: 'Top Menu' },
      { name: 'PopUpMenu', code: 'PS3:40', desc: 'Pop Up Menu' },
      { name: 'Eject', code: 'PS3:16', desc: 'Eject' },
      { name: 'Display', code: 'PS3:70', desc: 'Display' },
      { name: 'Subtitle', code: 'PS3:63', desc: 'Subtitle' },
      { name: 'Audio', code: 'PS3:64', desc: 'Audio' },
      { name: 'Angle', code: 'PS3:65', desc: 'Angle' },
      { name: 'StepBack', code: 'PS3:60', desc: 'Step / Slow back' },
      { name: 'StepForward', code: 'PS3:61', desc: 'Step / Slow forward' },
      { name: 'Red', code: 'PS3:81', desc: 'Red' },
      { name: 'Green', code: 'PS3:82', desc: 'Green' },
      { name: 'Yellow', code: 'PS3:83', desc: 'Yellow' },
      { name: 'Blue', code: 'PS3:80', desc: 'Blue' }
    ]
  }
];

export class HarmonyAppDevicesStudio extends HarmonyAppActivitiesSim {
  renderControlView() {
    const cont = document.getElementById('controlDeviceWorkspace');
    if (!cont) return;

    const allDevs = this.inventory.devices || [];
    if (!allDevs.length) {
      cont.innerHTML = `<div class="card"><div class="muted">${t('studio_no_devices_stored')}</div></div>`;
      return;
    }
    const devs = allDevs.filter(d => !d.hideInDevicesTab);
    if (!devs.length) {
      cont.innerHTML = `<div class="card"><div class="muted">${t('devices_all_hidden')}</div></div>`;
      return;
    }

    if (!this.selectedDeviceId || !devs.some(d => String(d.id) === String(this.selectedDeviceId))) {
      this.selectedDeviceId = devs[0].id;
    }

    const curDev = devs.find(d => String(d.id) === String(this.selectedDeviceId));
    this.remoteEngine.render(cont, {
      scope: 'device',
      target: curDev,
      iconSvg: getDeviceIconSvg(curDev.type, curDev.manufacturer, curDev.model, curDev.icon || curDev.Icon || '', 18),
      availableDevices: [curDev],
      selectableDevices: devs,
      onSelectDevice: (devId) => {
        this.selectedDeviceId = devId;
        this.renderControlView();
      },
      commandsMap: this.deviceCommandsMap,
      onSendCommand: async (devId, cmd, action, opts = {}) => {
        await this.client.sendCommand(devId, cmd, action, { live: true, ...opts });
      }
    });
  }

  /* -------------------------------------------------------------
   * 5. IR Setup View
   * ------------------------------------------------------------- */
  renderIrView(preserveDeviceId = null) {
    const devs = this.inventory.devices || [];
    const targetId = preserveDeviceId || this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
    ['wizardDevice', 'verifyDevice', 'irdbDevice', 'manageDeviceSelect', 'harmonyTargetDevSelect'].forEach(id => {
      const el = document.getElementById(id);
      if (el) {
        const curVal = targetId || el.value;
        el.innerHTML = devs.map(d => `<option value="${escapeHtml(d.id)}">${escapeHtml(d.name || d.id)}</option>`).join('');
        if (curVal && devs.some(d => String(d.id) === String(curVal))) {
          el.value = String(curVal);
        }
      }
    });
    this.updateStudioDeviceView();

    if (window.innerWidth <= 768) {
      const activeBtn = document.querySelector('#irStudioMobileNav .segmented-btn.active');
      const tab = activeBtn ? activeBtn.getAttribute('data-ir-tab') : 'cmds';
      const colLeft = document.getElementById('irStudioColLeft');
      const colRight = document.getElementById('irStudioColRight');
      const devProp = document.getElementById('devicePropertiesBox');
      const cmdsWrap = document.getElementById('curDevCmdsWrap');
      if (tab === 'cmds') {
        if (colLeft) colLeft.style.display = 'flex';
        if (colRight) colRight.style.display = 'none';
        if (devProp) devProp.style.display = 'none';
        if (cmdsWrap) cmdsWrap.style.display = 'block';
      } else if (tab === 'add') {
        if (colLeft) colLeft.style.display = 'none';
        if (colRight) colRight.style.display = 'flex';
      } else if (tab === 'settings') {
        if (colLeft) colLeft.style.display = 'flex';
        if (colRight) colRight.style.display = 'none';
        if (devProp) devProp.style.display = 'block';
        if (cmdsWrap) cmdsWrap.style.display = 'none';
      }
    }
  }

  getPluginForType(type) {
    if (!type) return null;
    const sType = String(type).trim();
    if (sType.startsWith('plugin:')) {
      const pid = sType.substring(7);
      return (this.installedPlugins || []).find(p => p.id === pid) || { id: pid };
    }
    return (this.installedPlugins || []).find(p => p.id === sType || (p.device_definition?.device_type && p.device_definition.device_type.toLowerCase() === sType.toLowerCase()) || (p.device_definition?.display_name && p.device_definition.display_name.toLowerCase() === sType.toLowerCase()));
  }

  updateStudioDeviceView() {
    const sel = document.getElementById('manageDeviceSelect');
    if (!sel) return;
    const devs = this.inventory.devices || [];
    let dev = null;
    if (this.selectedIrDeviceId && devs.some(d => String(d.id) === String(this.selectedIrDeviceId))) {
      dev = devs.find(d => String(d.id) === String(this.selectedIrDeviceId));
    } else if (sel.value && devs.some(d => String(d.id) === String(sel.value))) {
      dev = devs.find(d => String(d.id) === String(sel.value));
    } else {
      dev = devs[0];
    }
    if (!dev) {
      const nameEl = document.getElementById('curDevName');
      if (nameEl) nameEl.textContent = t('no_devices_found');
      return;
    }
    this.selectedIrDeviceId = String(dev.id);
    this.currentIrDeviceId = String(dev.id);
    if (sel.value !== String(dev.id)) sel.value = String(dev.id);

    // A combined device shows the panels of one of its transports at a time (studioView); the
    // commands saved from them go over that transport
    const fullDev = dev;
    dev = this.studioView(fullDev);
    if (this.client) this.client.commandTransport = dev.combined
      ? { deviceId: String(dev.id), transport: dev.transport, ...(dev.transport === 'plugin' && dev.plugin ? { plugin: dev.plugin } : {}) }
      : null;
    this.renderCombinedControls(fullDev, dev);

    // Sync other hidden dropdowns & target selector
    ['wizardDevice', 'verifyDevice', 'irdbDevice', 'harmonyTargetDevSelect'].forEach(id => {
      const el = document.getElementById(id);
      if (el) el.value = String(dev.id);
    });

    const nameEl = document.getElementById('curDevName');
    const detailsEl = document.getElementById('curDevDetails');
    const countEl = document.getElementById('curDevCmdCount');
    const portEl = document.getElementById('curDevPortSelect');
    const mqttTopicInput = document.getElementById('devMqttTopic');
    if (nameEl) nameEl.textContent = dev.name || tf('device_n', { id: dev.id });
    const pluginDef = this.getPluginForType(dev.type) || (dev.plugin ? (this.installedPlugins || []).find(p => p.id === dev.plugin) : null);
    const isPlugin = !!(pluginDef || dev.plugin || (dev.type && dev.type.startsWith('plugin:')));
    const pluginId = dev.plugin || pluginDef?.id || (dev.type?.startsWith('plugin:') ? dev.type.substring(7) : '');
    if (detailsEl) {
      if (isPlugin) {
        // a password field of the plugin is never shown
        const secretKeys = new Set((Array.isArray(pluginDef?.device_definition?.config_fields) ? pluginDef.device_definition.config_fields : [])
          .filter(f => f && f.type === 'password').map(f => f.key));
        const cfgSummary = dev.config && typeof dev.config === 'object'
          ? Object.entries(dev.config).map(([k, v]) => `${k}: ${secretKeys.has(k) ? '••••' : v}`).join(', ') : '';
        detailsEl.textContent = tf('studio_plugin_details_line', { plugin: pluginId, config: cfgSummary ? ' • (' + cfgSummary + ')' : '', name: dev.name || dev.id });
      } else {
        detailsEl.textContent = tf('studio_device_details_line', { type: dev.type || t('device_type_appliance'), brand: dev.manufacturer || t('unknown'), model: dev.model || t('unknown') });
      }
    }
    if (countEl) countEl.textContent = (dev.commands || []).length;
    if (portEl) {
      const p = (dev.controlPort !== undefined) ? dev.controlPort : 7;
      portEl.value = String(p);
    }

    const isBt = !isPlugin && (dev.type === 'BT' || dev.type === 'Bluetooth' || dev.isBt);
    const isMqtt = !isPlugin && !isBt && (dev.type === 'MQTT' || dev.mqttEnabled);
    /* IR: not a plugin, Bluetooth, MQTT, HTTP or TCP device, as in the Edit box and the Hub's
     * sanitizer (a type list hid the blaster row of an IR device of another type on a redraw) */
    const isIr = !isPlugin && !isBt && !isMqtt && !this.isNetDevice(dev);

    const blasterBox = document.getElementById('curDevBlasterBox');
    if (blasterBox) blasterBox.style.display = isIr ? 'flex' : 'none';

    const devEditBtBox = document.getElementById('devEditBtReconnectBox');
    if (devEditBtBox) devEditBtBox.style.display = isBt ? 'block' : 'none';

    const btBox = document.getElementById('curDevBtBox');
    if (btBox) {
      btBox.style.display = isBt ? 'block' : 'none';
      const btBadge = document.getElementById('curDevBtStatusBadge');
      const btHostAddrText = document.getElementById('curDevBtHostAddrText');
      const connBtn = document.getElementById('btnCurDevBtConnect');
      const disconnBtn = document.getElementById('btnCurDevBtDisconnect');
      const unpairBtn = document.getElementById('btnCurDevBtUnpair');
      const knownHostRow = document.getElementById('curDevBtKnownHostRow');
      const knownHostSel = document.getElementById('curDevBtKnownHostSelect');
      const btAutoRec = document.getElementById('curDevBtAutoReconnect');
      const btDur = document.getElementById('curDevBtDuration');
      const btDly = document.getElementById('curDevBtDelay');

      const hostAddr = dev.bdaddr || dev.btHost || '';
      const hasHost = Boolean(hostAddr && hostAddr !== '00:00:00:00:00:00');

      if (btHostAddrText) {
        btHostAddrText.textContent = hasHost ? hostAddr : t('none_unpaired');
      }
      if (btBadge) {
        btBadge.textContent = hasHost ? t('host_paired') : t('unpaired_state');
        btBadge.className = hasHost ? 'badge badge-success mini' : 'badge subtle mini';
      }
      if (connBtn) connBtn.style.display = hasHost ? 'inline-block' : 'none';
      if (disconnBtn) disconnBtn.style.display = hasHost ? 'inline-block' : 'none';
      if (unpairBtn) unpairBtn.style.display = hasHost ? 'inline-block' : 'none';

      // Query live status to see if active link is connected
      if (this.client && typeof this.client.getBtStatus === 'function') {
        this.client.getBtStatus().then(st => {
          if (!st) return;
          const hosts = st.hosts || (st.host?.addr ? [st.host] : []);
          const activeHost = st.host || {};
          if (hasHost && btBadge) {
            const isConn = (activeHost.connected && activeHost.addr && activeHost.addr.toLowerCase() === hostAddr.toLowerCase()) ||
              hosts.some(h => h.connected && h.addr && h.addr.toLowerCase() === hostAddr.toLowerCase());
            btBadge.textContent = isConn ? t('connected') : t('host_paired');
            btBadge.className = isConn ? 'badge ok mini' : 'badge badge-secondary mini';
            if (connBtn) {
              connBtn.disabled = isConn;
              connBtn.textContent = isConn ? t('connected') : t('connect');
            }
            if (disconnBtn) {
              disconnBtn.disabled = !isConn;
            }
          }
          if (knownHostRow && knownHostSel) {
            if (hosts.length > 0) {
              knownHostRow.style.display = 'flex';
              knownHostSel.innerHTML = `<option value="">${t('link_known_host_opt')}</option>` +
                hosts.map(h => `<option value="${escapeHtml(h.addr)}">${escapeHtml(h.name || h.addr)} (${escapeHtml(h.addr)})</option>`).join('');
            } else {
              knownHostRow.style.display = 'none';
            }
          }
        }).catch(() => { });
      }

      if (btAutoRec) {
        let recVal = 1;
        if (dev.bt_auto_reconnect !== undefined && dev.bt_auto_reconnect !== null) {
          recVal = Number(dev.bt_auto_reconnect) === 0 ? 0 : 1;
        } else if (dev.btAutoReconnect !== undefined && dev.btAutoReconnect !== null) {
          recVal = Number(dev.btAutoReconnect) === 0 ? 0 : 1;
        }
        btAutoRec.value = String(recVal);
      }
      if (btDur) {
        const dVal = dev.btReconnectDurationSec !== undefined ? dev.btReconnectDurationSec : 0;
        btDur.value = dVal > 0 ? dVal : '';
      }
      if (btDly) {
        const dVal = dev.btReconnectDelaySec !== undefined ? dev.btReconnectDelaySec : -1;
        btDly.value = dVal >= 0 ? dVal : '';
      }
      const btTrigSel = document.getElementById('curDevBtTriggerCmd');
      if (btTrigSel) {
        let html = `<option value="">${t('opt_none_fallback')}</option>`;
        const allDevs = this.inventory?.devices || [];
        allDevs.forEach(d => {
          const cmds = (this.deviceCommandsMap && this.deviceCommandsMap[d.id]) || d.commands || [];
          if (cmds.length > 0) {
            let typeLabel = '';
            if (d.type === 'MQTT' || d.mqttEnabled) typeLabel = 'MQTT';
            else if (d.type === 'BT' || d.type === 'Bluetooth' || d.isBt) typeLabel = 'Bluetooth';
            else if (d.type) typeLabel = d.type;
            else typeLabel = 'IR';
            html += `<optgroup label="${escapeHtml(d.name || d.id || t('device_default'))} (${typeLabel})">`;
            cmds.forEach(c => {
              const cName = typeof c === 'string' ? c : (c.name || '');
              if (cName) {
                const val = `${d.id}:${cName}`;
                html += `<option value="${escapeHtml(val)}">${escapeHtml(cName)}</option>`;
              }
            });
            html += `</optgroup>`;
          }
        });
        btTrigSel.innerHTML = html;

        const currentTrigDev = dev.btTriggerDeviceId || '';
        const currentTrigCmd = dev.btTriggerCommandName || '';
        if (currentTrigDev && currentTrigCmd) {
          btTrigSel.value = `${currentTrigDev}:${currentTrigCmd}`;
        } else if (currentTrigCmd && currentTrigCmd.includes(':')) {
          btTrigSel.value = currentTrigCmd;
        } else if (currentTrigCmd) {
          const optMatch = btTrigSel.querySelector(`option[value="${dev.id}:${currentTrigCmd}"]`) ||
                           btTrigSel.querySelector(`option[value$=":${currentTrigCmd}"]`);
          if (optMatch) {
            btTrigSel.value = optMatch.value;
          } else {
            btTrigSel.value = '';
          }
        } else {
          btTrigSel.value = '';
        }
      }
    }

    const setInputVal = (id, val, defVal = '') => {
      const el = document.getElementById(id);
      if (el) el.value = (val !== undefined && val !== null) ? val : defVal;
    };
    setInputVal('devInterDeviceDelay', dev.inter_device_delay !== undefined ? dev.inter_device_delay : dev.interDeviceDelay, 100);
    setInputVal('devInterKeyDelay', dev.inter_key_delay !== undefined ? dev.inter_key_delay : dev.interKeyDelay, 100);
    setInputVal('devHoldInterKeyDelay', dev.hold_inter_key_delay !== undefined ? dev.hold_inter_key_delay : dev.holdInterKeyDelay, 200);
    setInputVal('devPowerOnDelay', dev.power_on_delay !== undefined ? dev.power_on_delay : dev.powerOnDelay, 1500);
    // empty when the device has none: the Hub then uses 3 (the placeholder)
    setInputVal('devPressMinRepeats', dev.pressMinRepeats, '');
    // every command of the device, also those of a combined device's other transports
    this.renderDeviceInputs(fullDev);
    const pwrAlwaysCheck = document.getElementById('devIsPowerAlwaysOn');
    if (pwrAlwaysCheck) pwrAlwaysCheck.checked = Boolean(dev.is_power_always_on || dev.isPowerAlwaysOn);
    const hideCheck = document.getElementById('devHideOnRemote');
    if (hideCheck) hideCheck.checked = Boolean(dev.hideOnRemote);
    const hideTabCheck = document.getElementById('devHideInDevicesTab');
    if (hideTabCheck) hideTabCheck.checked = Boolean(dev.hideInDevicesTab);

    const editName = document.getElementById('editDevName');
    const editType = document.getElementById('editDevType');
    const editMfg = document.getElementById('editDevMfg');
    const editMdl = document.getElementById('editDevModel');
    const editIcn = document.getElementById('editDevIcon');
    if (editName) editName.value = dev.name || '';
    if (editType) {
      editType.disabled = true;
      editType.title = t('plg_type_locked');
      if (dev.combined) {
        editType.value = 'Combined';
      } else if (isPlugin) {
        const plugVal = (dev.type && dev.type.startsWith('plugin:')) ? dev.type : (pluginId ? `plugin:${pluginId}` : dev.type);
        let opt = editType.querySelector(`option[value="${plugVal}"]`) || editType.querySelector(`option[value="${dev.type}"]`);
        if (!opt) {
          let optgroup = document.getElementById('editDevTypePluginGroup');
          if (!optgroup) {
            optgroup = document.createElement('optgroup');
            optgroup.id = 'editDevTypePluginGroup';
            optgroup.label = t('plg_community_plugins');
            editType.appendChild(optgroup);
          }
          opt = document.createElement('option');
          opt.value = plugVal;
          opt.textContent = tf('plg_type_option', { name: pluginDef?.device_definition?.display_name || pluginDef?.name || pluginId });
          optgroup.appendChild(opt);
        }
        editType.value = opt.value;
      } else if (isBt) {
        editType.value = 'BT';
      } else if (isMqtt) {
        editType.value = 'MQTT';
      } else {
        editType.value = dev.type || 'IR';
      }
    }
    const devEditTimingsBox = document.getElementById('devEditTimingsBox');
    if (devEditTimingsBox) devEditTimingsBox.style.display = isIr ? 'block' : 'none';
    if (typeof this.handleEditDeviceTypeChanged === 'function') {
      const editTypeVal = dev.combined ? (dev.combined.plugin ? `plugin:${dev.combined.plugin}` : 'Combined')
        : (editType ? editType.value : (dev.type || 'IR'));
      const primaryCfg = (dev.plugins && dev.plugin && dev.plugins[dev.plugin]) || dev.config;
      this.handleEditDeviceTypeChanged(editTypeVal, dev.plugins ? { ...dev, config: primaryCfg } : (primaryCfg || dev));
    }
    if (editMfg) editMfg.value = dev.manufacturer || '';
    if (editMdl) editMdl.value = dev.model || '';
    if (editIcn) {
      const rawIcn = (dev.icon || '').toLowerCase();
      const iconMap = {
        '1': 'tv', 'television': 'tv', 'tv': 'tv',
        '5': 'receiver', 'amplifier': 'receiver', 'avr': 'receiver', 'receiver': 'receiver',
        '10': 'pc', 'computer': 'pc', 'laptop': 'pc',
        '16': 'cable', 'satellite': 'cable', 'stb': 'cable',
        '33': 'streamer', 'media': 'streamer',
        '63': 'light', 'lights': 'light', 'bulb': 'light',
        'soundbar': 'soundbar', 'speaker': 'soundbar',
        'playstation': 'ps', 'ps': 'ps', 'ps4': 'ps', 'ps5': 'ps',
        'xbox': 'xbox', 'switch': 'switch', 'nintendo': 'switch',
        'shield': 'shield', 'apple': 'apple', 'firetv': 'firetv', 'roku': 'roku',
        'bluray': 'bluray', 'dvd': 'bluray', 'projector': 'projector',
        'sonos': 'sonos', 'heos': 'heos', 'plug': 'plug', 'blinds': 'blinds',
        'thermostat': 'thermostat', 'fan': 'fan', 'generic': 'generic'
      };
      editIcn.value = iconMap[rawIcn] || rawIcn || 'tv';
      if (!editIcn.value) editIcn.value = 'generic';
      this.updateBadgeForSelect(editIcn, 'devIconPreviewBadge');
    }
    if (mqttTopicInput) {
      mqttTopicInput.value = dev.mqttTopic || `{base_topic}/button/${(dev.name || 'dev').toLowerCase().replace(/\s+/g, '_')}/{command}`;
    }

    const mqttPulseInput = document.getElementById('devMqttPulse');
    if (mqttPulseInput) {
      mqttPulseInput.value = dev.mqttPulseMs || 1000;
    }

    const mqttEnabledCheck = document.getElementById('devMqttEnabled');
    const mqttBadge = document.getElementById('devMqttEnabledBadge');
    const isMqttEn = Boolean(dev.mqttEnabled);
    if (mqttEnabledCheck) {
      mqttEnabledCheck.checked = isMqttEn;
    }
    if (mqttBadge) {
      mqttBadge.className = isMqttEn ? 'badge badge-success mini' : 'badge badge-secondary mini';
      mqttBadge.textContent = isMqttEn ? t('enabled_lbl') : t('disabled');
    }

    this.renderStudioCommandsList(dev);
    this.updateStudioAddPanels(dev);
  }

  // The device's inputs table (docs/API.md 3.2); rows: the rows to draw (default: the device's
  // list, or the rows being edited when the same device is drawn again before its save, as after
  // a command dialog or a live refresh: they follow a command renamed meanwhile, by its id). A Home
  // Assistant device's list is shown read only.
  renderDeviceInputs(dev, rows = null) {
    const list = document.getElementById('devInputsList');
    if (!list || !dev) return;
    const same = this.devInputsDeviceId === String(dev.id);
    const refs = (dev.commands || []).map(c => ({ id: c?.id, name: (c && c.name) || '' }));
    if (!rows && same && this.devInputsDirty) rows = followCommandRenames(readInputRows(list), this.devInputsCommandRefs, refs);
    this.devInputsCommandRefs = refs;
    if (!same) this.devInputsDirty = false;
    this.devInputsDeviceId = String(dev.id);
    const readOnly = inputsReadOnly(dev);
    this.devInputsReadOnly = readOnly;
    this.devInputsCommands = (dev.commands || []).map(c => (c && c.name) || '').filter(Boolean);
    this.devInputsMacros = macroCommandNames(dev);
    list.innerHTML = renderInputRows(rows || deviceInputs(dev), this.devInputsCommands, readOnly, this.devInputsMacros);
    const add = document.getElementById('btnAddDevInput');
    if (add) add.style.display = readOnly ? 'none' : '';
    const hint = document.getElementById('devInputsHint');
    if (hint) {
      const key = readOnly ? 'dev_inputs_ha' : 'dev_inputs_hint';
      hint.setAttribute('data-i18n', key);
      hint.textContent = t(key);
    }
    // an input reached by several commands names a sequence of the device
    const macroHint = document.getElementById('devInputsMacroHint');
    if (macroHint) {
      macroHint.textContent = tf('dev_inputs_hint_macro', { button: t('dev_macro_new_btn') });
      macroHint.style.display = readOnly ? 'none' : '';
    }
  }

  renderStudioCommandsList(dev) {
    const listEl = document.getElementById('curDevCmdsList');
    if (!listEl) return;
    const filter = (document.getElementById('curDevCmdFilter')?.value || '').toLowerCase().trim();
    const cmds = (dev.commands || []).filter(c => !filter || c.name.toLowerCase().includes(filter));

    if (cmds.length === 0) {
      listEl.innerHTML = `<div class="muted mini" style="padding: 12px; text-align: center;">${(dev.commands || []).length === 0 ? t('no_cmds_saved_add_right') : t('no_cmds_match_filter')}</div>`;
      return;
    }

    const isBt = (dev.type === 'BT' || dev.type === 'Bluetooth' || dev.isBt);

    listEl.innerHTML = cmds.map(c => {
      const isLocked = isBt && (c.name === 'Connect' || c.name === 'Disconnect');
      const cPlug = this.commandPluginId(c, dev);
      const cCfg = (c.transport === 'plugin' && cPlug && dev.combined?.plugins?.[cPlug]) ? dev.combined.plugins[cPlug] : dev.config;
      const trBadge = c.transport === 'macro'
        ? t('macro_badge_short')
        : (dev.combined && c.transport
          ? (c.transport === 'plugin' && cPlug ? this.pluginLabel(cPlug) : c.transport.toUpperCase())
          : '');
      const clsBadge = (c.commandClass === 'repeatable' || c.commandClass === 'fire_once')
        ? t(c.commandClass === 'repeatable' ? 'cmd_class_badge_repeat' : 'cmd_class_badge_once')
        : '';
      return `
        <div style="display: flex; justify-content: space-between; align-items: center; padding: 6px 10px; background: var(--bg-card); border-radius: var(--radius-sm); margin-bottom: 4px; border: 1px solid var(--border);">
          <div style="display: flex; align-items: center; gap: 6px; flex-wrap: wrap;">
            <strong style="font-size: 13px; color: var(--text-main);">${escapeHtml(c.name)}</strong>
            ${trBadge ? `<span class="badge subtle mini" style="font-size: 10px;" translate="no">${escapeHtml(trBadge)}</span>` : ''}
            ${clsBadge ? `<span class="badge subtle mini" style="font-size: 10px;">${escapeHtml(clsBadge)}</span>` : ''}
            ${isLocked ? `<span class="badge subtle mini" style="font-size: 10px;">${t('badge_locked')}</span>` : ''}
            ${irAltBadgeHtml(c, cCfg)}
          </div>
          <div style="display: flex; gap: 6px; align-items: center;">
            <button type="button" class="btn btn-xs btn-secondary btn-studio-test" data-dev="${escapeHtml(dev.id)}" data-cmd="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plugin="${escapeHtml(cPlug)}" title="${escapeHtml(t('send_command_title'))}">▶ ${t('test')}</button>
            <button type="button" class="btn btn-xs btn-ghost btn-studio-edit" data-dev="${escapeHtml(dev.id)}" data-cmd="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plugin="${escapeHtml(cPlug)}" title="${escapeHtml(t('edit_command_title'))}">✎ ${t('edit')}</button>
            ${isLocked ? '' : `<button type="button" class="btn btn-xs btn-ghost btn-studio-del" data-dev="${escapeHtml(dev.id)}" data-cmd="${escapeHtml(c.name)}" data-cmd-id="${escapeHtml(c.id || '')}" data-tr="${escapeHtml(c.transport || '')}" data-plugin="${escapeHtml(cPlug)}" style="color: var(--danger);" title="${escapeHtml(t('delete_command_title'))}">✕</button>`}
          </div>
        </div>
      `;
    }).join('');

    const cmdOpts = (btn) => {
      const opts = {};
      const cid = btn.getAttribute('data-cmd-id');
      const tr = btn.getAttribute('data-tr');
      const plug = btn.getAttribute('data-plugin');
      if (cid) opts.commandId = cid;
      if (tr) opts.transport = tr;
      if (plug) opts.plugin = plug;
      return opts;
    };

    listEl.querySelectorAll('.btn-studio-test').forEach(btn => {
      btn.addEventListener('click', async (e) => {
        e.stopPropagation();
        const dId = btn.getAttribute('data-dev');
        const cmd = btn.getAttribute('data-cmd');
        btn.textContent = '...';
        try {
          await this.client.sendCommand(dId, cmd, 'tap', cmdOpts(btn));
          btn.textContent = `✓ ${t('sent_short')}`;
          setTimeout(() => { btn.textContent = `▶ ${t('test')}`; }, 1200);
        } catch (err) {
          alert(t('failed_to_send', 'Failed to send: ') + err.message);
          btn.textContent = `▶ ${t('test')}`;
        }
      });
    });

    listEl.querySelectorAll('.btn-studio-edit').forEach(btn => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const cmdId = btn.getAttribute('data-cmd-id');
        const cmdName = btn.getAttribute('data-cmd');
        const tr = btn.getAttribute('data-tr');
        const plug = btn.getAttribute('data-plugin');
        const c = (dev.commands || []).find(x =>
          (cmdId && x.id === cmdId) ||
          (x.name === cmdName && (!tr || x.transport === tr) && (!plug || this.commandPluginId(x, dev) === plug))
        ) || (dev.commands || []).find(x => x.name === cmdName);
        if (c) this.editStudioCommand(dev, c);
      });
    });

    listEl.querySelectorAll('.btn-studio-del').forEach(btn => {
      btn.addEventListener('click', async (e) => {
        e.stopPropagation();
        const dId = btn.getAttribute('data-dev');
        const cmd = btn.getAttribute('data-cmd');
        if (isBt && (cmd === 'Connect' || cmd === 'Disconnect')) {
          alert(t("bt_cmds_cannot_delete"));
          return;
        }
        if (!await showConfirm(tf('delete_cmd_from_dev_confirm', { cmd: cmd }), { title: t('delete_cmd', 'Delete Command'), okText: t('delete', 'Delete') })) return;
        try {
          await this.client.deleteCommand(dId, cmd, cmdOpts(btn));
          await this.refreshData();
          this.renderIrView();
        } catch (err) {
          alert(t('delete_failed', 'Delete failed: ') + err.message);
        }
      });
    });
  }

  /* The editor of a command from the studio's list. A combined device's command opens with the
     panels of its own transport. One whose transport is off the device's list is not opened: the
     editor would show it as a command of another transport and save it there, dropping its own
     fields. Returns whether it opened. */
  editStudioCommand(dev, c) {
    if (c.transport === 'macro') {
      this.openDevMacroModal(dev.combined || dev, c);
      return true;
    }
    const combined = dev.combined;
    if (combined && c.transport && !(combined.transports || []).includes(c.transport)) {
      showToast(tf('combined_tick_to_edit', { transport: this.transportLabel(c.transport, combined) }), 'warning', 6000);
      return false;
    }
    const cPlug = this.commandPluginId(c, dev);
    if (combined && c.transport && (c.transport !== dev.transport || (c.transport === 'plugin' && cPlug && cPlug !== dev.plugin))) {
      // the panels of the command's own transport (and plugin), then its editor
      this.studioTransports[String(dev.id)] = c.transport;
      if (c.transport === 'plugin' && cPlug) {
        this.studioPlugins = this.studioPlugins || {};
        this.studioPlugins[String(dev.id)] = cPlug;
      }
      this.updateStudioDeviceView();
      this.openCommandEditModal(this.studioView(combined, c.transport, cPlug), c);
    } else {
      this.openCommandEditModal(dev, c);
    }
    return true;
  }

  openCommandEditModal(dev, c) {
    if (c?.transport === 'macro') {
      this.openDevMacroModal(dev.combined || dev, c);
      return;
    }
    if (this.isNetDevice(dev)) {
      this.fillNetCommand(dev, c);
      return;
    }
    const modal = document.getElementById('cmdEditModal');
    if (!modal) return;
    document.getElementById('editCmdDevId').value = String(dev.id);
    document.getElementById('editCmdOldName').value = c.name;
    document.getElementById('editCmdName').value = c.name;
    const rawVal = c.raw || c.keyCode || '';
    document.getElementById('editCmdPayload').value = rawVal;

    const pluginDef = this.getPluginForType(dev.type) || (dev.plugin ? (this.installedPlugins || []).find(p => p.id === dev.plugin) : null);
    const isPlugin = !!(pluginDef || dev.plugin || (dev.type && dev.type.startsWith('plugin:')) || (rawVal && rawVal.startsWith('PLUGIN:')));
    const isBt = (dev.type === 'BT' || dev.type === 'Bluetooth' || dev.isBt);
    const isMqtt = (dev.type === 'MQTT' || dev.mqttEnabled);
    const isIr = !isPlugin && !isBt && !isMqtt;

    const typeWrap = document.getElementById('editCmdTypeWrap');
    const btHint = document.getElementById('editCmdBtHint');
    const irOpts = document.getElementById('editCmdIrOptions');
    const payloadWrap = document.getElementById('editCmdPayloadWrap');
    const payloadLabel = payloadWrap?.querySelector('label');

    if (typeWrap) typeWrap.style.display = isIr ? 'block' : 'none';
    if (btHint) btHint.style.display = isBt ? 'block' : 'none';
    if (irOpts) irOpts.style.display = isIr ? 'grid' : 'none';
    if (payloadWrap) payloadWrap.style.display = isMqtt ? 'none' : 'block';

    const payloadInp = document.getElementById('editCmdPayload');
    if (isPlugin) {
      if (payloadLabel) payloadLabel.textContent = t('plg_keycode_label');
      if (payloadInp) payloadInp.placeholder = tf('plg_keycode_placeholder', { id: pluginDef?.id || dev.plugin || 'plugin' });
    } else if (isBt) {
      if (payloadLabel) payloadLabel.textContent = t('cmd_bt_hid_code_label');
      if (payloadInp) payloadInp.placeholder = t('cmd_bt_hid_code_placeholder');
    } else {
      if (payloadLabel) payloadLabel.textContent = t('command_data_signal');
      if (payloadInp) payloadInp.placeholder = t('ph_cmd_payload_formats');
    }

    let modeVal = 'raw';
    if (isPlugin) {
      modeVal = 'plugin';
    } else if (isBt) {
      modeVal = 'bt';
    } else if (isMqtt) {
      modeVal = 'mqtt';
    } else {
      modeVal = (rawVal.startsWith('G:') || c.type === 'keycode') ? 'keycode' : 'raw';
    }
    const typeSelect = document.getElementById('editCmdType');
    if (typeSelect && isIr) {
      typeSelect.value = modeVal;
    }

    document.getElementById('editCmdRepeats').value = c.repeats || 3;
    document.getElementById('editCmdPort').value = String(c.port || 0);
    const clsEl = document.getElementById('editCmdClass');
    if (clsEl) clsEl.value = (c.commandClass === 'repeatable' || c.commandClass === 'fire_once') ? c.commandClass : 'auto';

    const stat = document.getElementById('cmdEditStatus');
    if (stat) stat.textContent = '';

    modal.dataset.deviceType = isPlugin ? 'PLUGIN' : (isBt ? 'BT' : (isMqtt ? 'MQTT' : 'IR'));
    modal.dataset.commandId = c.id || '';
    // Test sends a changed Bluetooth code as typed (issue #725): the saved code, and the host
    modal.dataset.savedCode = rawVal;
    modal.dataset.btHost = isBt ? (dev.bdaddr || dev.btHost || '') : '';
    // a command of a combined device is saved over its own transport (and plugin)
    modal.dataset.transport = dev.combined ? (c.transport || dev.transport) : '';
    modal.dataset.plugin = dev.combined && (c.transport === 'plugin' || dev.transport === 'plugin')
      ? (this.commandPluginId(c, dev) || dev.plugin || '')
      : '';
    modal.style.display = 'flex';
  }

  async submitNewDeviceProfile() {
    const name = document.getElementById('newDeviceName')?.value.trim();
    const type = document.getElementById('newDeviceType')?.value || 'IR';
    const manufacturer = document.getElementById('newDeviceManufacturer')?.value.trim();
    const model = document.getElementById('newDeviceModel')?.value.trim();
    const status = document.getElementById('profileStatus');

    const pluginDef = this.getPluginForType(type);
    const isPlugin = !!pluginDef;
    const pluginId = pluginDef?.id || (type.startsWith('plugin:') ? type.substring(7) : null);
    let effectiveMfg = manufacturer;
    let effectiveModel = model;
    if (isPlugin) {
      if (!effectiveMfg) effectiveMfg = pluginDef?.author || pluginDef?.name || 'Community';
      if (!effectiveModel) effectiveModel = pluginDef?.device_definition?.device_type || pluginId;
    }

    if (!name || (!isPlugin && (!effectiveMfg || !effectiveModel))) return alert(t("name_mfr_model_required"));
    if (type === 'Combined') return this.submitNewCombinedDevice({ name, manufacturer, model, status });
    try {
      if (status) status.textContent = t('saving_new_device');
      const icon = document.getElementById('newDeviceIcon')?.value || 'tv';
      const existingIds = new Set((this.inventory.devices || []).map(d => String(d.id)));
      let cand = 1;
      while (existingIds.has(String(cand))) {
        cand++;
      }
      const generatedDevId = String(cand);
      const devPayload = {
        deviceId: generatedDevId,
        id: generatedDevId,
        name,
        type,
        manufacturer: effectiveMfg || 'Generic',
        model: effectiveModel || 'Generic',
        icon
      };

      if (isPlugin) {
        devPayload.type = type;
        devPayload.plugin = pluginId;
        const cfg = {};
        if (pluginDef?.device_definition?.config_fields) {
          for (const f of pluginDef.device_definition.config_fields) {
            const inp = document.getElementById(`plug_cfg_${f.key}`);
            if (pluginFieldIsBoolean(f)) {
              cfg[f.key] = inp ? !!inp.checked : configFlagOn(f.default);
              continue;
            }
            const val = inp ? inp.value : '';
            cfg[f.key] = (f.type === 'number') ? Number(val || f.default || 0) : (val !== undefined && val !== null && val !== '' ? val : (f.default !== undefined ? f.default : ''));
          }
        }
        devPayload.config = cfg;

        const defaultCmds = pluginDef?.device_definition?.default_commands;
        if (defaultCmds && defaultCmds.length > 0) {
          devPayload.commands = defaultCmds.map(c => pluginDefaultCommand(c, pluginId));
        }
      }
      if (type === 'MQTT') {
        devPayload.mqttTopic = `{base_topic}/button/${name.toLowerCase().replace(/\s+/g, '_')}/{command}`;
        devPayload.mqttEnabled = 1;
        devPayload.mqttPulseMs = 1000;
      }
      const res = await this.client.saveNewDevice(devPayload);
      if (res && res.ok === false) {
        throw new Error(res.error || res.message || t('failed_save_device_hub'));
      }
      const newDevId = res?.deviceId || res?.id || generatedDevId;
      if (newDevId) {
        if (type === 'BT') {
          const btButtons = [
            { name: 'Power', raw: 'HID:01:0081' },
            { name: 'Select', raw: 'HID:07:0028' },
            { name: 'DirectionUp', raw: 'HID:07:0052' },
            { name: 'DirectionDown', raw: 'HID:07:0051' },
            { name: 'DirectionLeft', raw: 'HID:07:0050' },
            { name: 'DirectionRight', raw: 'HID:07:004F' },
            { name: 'Back', raw: 'HID:07:0029' },
            { name: 'Home', raw: 'HID:07:004A' },
            { name: 'Menu', raw: 'HID:07:0076' },
            { name: 'VolumeUp', raw: 'HID:0C:00E9' },
            { name: 'VolumeDown', raw: 'HID:0C:00EA' },
            { name: 'Mute', raw: 'HID:0C:00E2' },
            { name: 'Play', raw: 'HID:0C:00B0' },
            { name: 'Pause', raw: 'HID:0C:00B1' },
            { name: 'Connect', raw: 'HID:00:0000' },
            { name: 'Disconnect', raw: 'HID:00:0000' }
          ];
          for (const b of btButtons) {
            await this.client.saveLearnedCommand({ deviceId: newDevId, name: b.name, raw: b.raw, mode: 'raw' }).catch(() => { });
          }
        } else if (type === 'MQTT') {
          const mqttButtons = [
            'PowerToggle', 'VolumeUp', 'VolumeDown', 'Mute', 'Play', 'Pause',
            'DirectionUp', 'DirectionDown', 'DirectionLeft', 'DirectionRight', 'Select'
          ];
          for (const m of mqttButtons) {
            await this.client.saveLearnedCommand({ deviceId: newDevId, name: m, raw: `G:MQTT:${m}`, mode: 'raw' }).catch(() => { });
          }
        }
      }
      if (status) status.innerHTML = `<span style="color:var(--success)">✓ ${t('device_created_ok')}</span>`;
      const nameInput = document.getElementById('newDeviceName');
      const mfgInput = document.getElementById('newDeviceManufacturer');
      const modelInput = document.getElementById('newDeviceModel');
      if (nameInput) nameInput.value = '';
      if (mfgInput) mfgInput.value = '';
      if (modelInput) modelInput.value = '';
      const box = document.getElementById('studioNewDeviceBox');
      if (box) {
        setTimeout(() => {
          box.style.display = 'none';
          if (status) status.textContent = '';
        }, 1500);
      }
      await this.refreshData();
      if (newDevId) this.selectedIrDeviceId = String(newDevId);
      this.renderIrView(newDevId);
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  openPowerSequenceModal() {
    const devId = this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    if (!dev) return alert(t("select_device_first_dot"));
    const modal = document.getElementById('powerSeqModal');
    if (!modal) return;
    const devNameEl = document.getElementById('powerSeqDevName');
    if (devNameEl) devNameEl.textContent = dev.name || dev.model || dev.id;

    this.powerSeqOwnerId = String(dev.id); // the step rows show and save this device (addSequenceStep)
    const pOn = dev.powerOnSequence || dev.power_on_sequence || dev.PowerOnActions || [];
    const pOff = dev.powerOffSequence || dev.power_off_sequence || dev.PowerOffActions || [];
    this.renderSequenceList('powerOnStepsList', Array.isArray(pOn) ? pOn : []);
    this.renderSequenceList('powerOffStepsList', Array.isArray(pOff) ? pOff : []);

    const stat = document.getElementById('powerSeqStatus');
    if (stat) stat.textContent = '';
    modal.style.display = 'flex';
  }

  closePowerSequenceModal() {
    const modal = document.getElementById('powerSeqModal');
    if (modal) modal.style.display = 'none';
    this.powerSeqOwnerId = null; // only the power step lists read it; cleared so nothing else can
  }

  async saveDevicePowerSequences() {
    const devId = this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    if (!dev) return;
    const stat = document.getElementById('powerSeqStatus');
    if (stat) stat.textContent = t('saving_sequences');
    try {
      const pOn = this.serializeSequence('powerOnStepsList');
      const pOff = this.serializeSequence('powerOffStepsList');
      await this.client.saveDevicePower({
        deviceId: dev.id,
        powerOnSequence: pOn,
        powerOffSequence: pOff
      });
      dev.powerOnSequence = pOn;
      dev.powerOffSequence = pOff;
      if (stat) stat.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
      setTimeout(() => this.closePowerSequenceModal(), 1000);
      await this.refreshData();
    } catch (err) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  updateStudioAddPanels(dev) {
    if (!dev) return;
    const isNet = this.isNetDevice(dev);
    const netTabsRow = document.getElementById('netAddTabsRow');
    const pNet = document.getElementById('addModeNet');
    if (netTabsRow) netTabsRow.style.display = isNet ? 'flex' : 'none';
    if (pNet) pNet.style.display = isNet ? 'block' : 'none';
    if (isNet) {
      for (const id of ['irAddTabsRow', 'btAddTabsRow', 'mqttAddTabsRow', 'pluginAddTabsRow', 'addModeLearn', 'addModeDb',
        'addModePaste', 'addModeBtPresets', 'addModeBtCustom', 'addModeMqtt', 'addModePluginPresets', 'addModePluginCustom']) {
        const el = document.getElementById(id);
        if (el) el.style.display = 'none';
      }
      this.renderNetPanel(dev);
      return;
    }
    const isPlugin = !!(dev.plugin || (dev.type && dev.type.startsWith('plugin:')));
    const isBt = !isPlugin && (dev.type === 'BT' || dev.type === 'Bluetooth' || dev.isBt);
    const isMqtt = !isPlugin && !isBt && (dev.type === 'MQTT' || dev.mqttEnabled);
    const isIr = !isPlugin && !isBt && !isMqtt;

    const irTabsRow = document.getElementById('irAddTabsRow');
    const btTabsRow = document.getElementById('btAddTabsRow');
    const mqttTabsRow = document.getElementById('mqttAddTabsRow');
    const pluginTabsRow = document.getElementById('pluginAddTabsRow');

    if (irTabsRow) irTabsRow.style.display = isIr ? 'flex' : 'none';
    if (btTabsRow) btTabsRow.style.display = isBt ? 'flex' : 'none';
    if (mqttTabsRow) mqttTabsRow.style.display = isMqtt ? 'flex' : 'none';
    if (pluginTabsRow) pluginTabsRow.style.display = isPlugin ? 'flex' : 'none';

    const pLearn = document.getElementById('addModeLearn');
    const pDb = document.getElementById('addModeDb');
    const pPaste = document.getElementById('addModePaste');
    const pBtPresets = document.getElementById('addModeBtPresets');
    const pBtCustom = document.getElementById('addModeBtCustom');
    const pMqtt = document.getElementById('addModeMqtt');
    const pPlugPresets = document.getElementById('addModePluginPresets');
    const pPlugCustom = document.getElementById('addModePluginCustom');

    if (isPlugin) {
      if (pLearn) pLearn.style.display = 'none';
      if (pDb) pDb.style.display = 'none';
      if (pPaste) pPaste.style.display = 'none';
      if (pBtPresets) pBtPresets.style.display = 'none';
      if (pBtCustom) pBtCustom.style.display = 'none';
      if (pMqtt) pMqtt.style.display = 'none';

      const activePlugTab = document.querySelector('.plug-add-tab.btn-primary')?.getAttribute('data-plug-mode') || 'presets';
      if (pPlugPresets) pPlugPresets.style.display = (activePlugTab === 'presets') ? 'block' : 'none';
      if (pPlugCustom) pPlugCustom.style.display = (activePlugTab === 'custom') ? 'block' : 'none';

      this.renderPluginPresetsList(dev);
    } else if (isBt) {
      if (pLearn) pLearn.style.display = 'none';
      if (pDb) pDb.style.display = 'none';
      if (pPaste) pPaste.style.display = 'none';
      if (pMqtt) pMqtt.style.display = 'none';
      if (pPlugPresets) pPlugPresets.style.display = 'none';
      if (pPlugCustom) pPlugCustom.style.display = 'none';

      const activeBtTab = document.querySelector('.bt-add-tab.btn-primary')?.getAttribute('data-bt-mode') || 'presets';
      if (pBtPresets) pBtPresets.style.display = (activeBtTab === 'presets') ? 'block' : 'none';
      if (pBtCustom) pBtCustom.style.display = (activeBtTab === 'custom') ? 'block' : 'none';

      this.renderBtPresetsList(dev);
    } else if (isMqtt) {
      if (pLearn) pLearn.style.display = 'none';
      if (pDb) pDb.style.display = 'none';
      if (pPaste) pPaste.style.display = 'none';
      if (pBtPresets) pBtPresets.style.display = 'none';
      if (pBtCustom) pBtCustom.style.display = 'none';
      if (pPlugPresets) pPlugPresets.style.display = 'none';
      if (pPlugCustom) pPlugCustom.style.display = 'none';
      if (pMqtt) pMqtt.style.display = 'block';

      this.updateMqttTopicPreview(dev);
      this.refreshMqttTopicPreview();
    } else if (isIr) {
      if (pBtPresets) pBtPresets.style.display = 'none';
      if (pBtCustom) pBtCustom.style.display = 'none';
      if (pMqtt) pMqtt.style.display = 'none';
      if (pPlugPresets) pPlugPresets.style.display = 'none';
      if (pPlugCustom) pPlugCustom.style.display = 'none';

      const activeTab = document.querySelector('.ir-add-tab.btn-primary')?.getAttribute('data-add-mode') || 'learn';
      if (pLearn) pLearn.style.display = (activeTab === 'learn') ? 'block' : 'none';
      if (pDb) pDb.style.display = (activeTab === 'database') ? 'block' : 'none';
      if (pPaste) pPaste.style.display = (activeTab === 'paste') ? 'block' : 'none';
    }
  }

  async renderPluginPresetsList(dev) {
    const cont = document.getElementById('plugPresetsContainer');
    if (!cont) return;
    const filter = (document.getElementById('plugPresetsFilter')?.value || '').toLowerCase().trim();
    const pluginId = dev.plugin || (dev.type && dev.type.startsWith('plugin:') ? dev.type.substring(7) : '');

    if ((!this.installedPlugins || this.installedPlugins.length === 0) && this.client && typeof this.client.getPlugins === 'function') {
      try {
        const res = await this.client.getPlugins();
        this.installedPlugins = Array.isArray(res) ? res : (res?.plugins || []);
      } catch (_) {}
    }

    const plug = (this.installedPlugins || []).find(p => p.id === pluginId);
    const defCmds = pluginSelectableCommands(plug);

    const existingCmds = dev.commands || [];
    const existingNames = new Set(existingCmds.map(c => (typeof c === 'string' ? c : (c.name || '')).toLowerCase()));

    const filtered = defCmds.filter(c => !filter || c.name.toLowerCase().includes(filter));
    if (filtered.length === 0) {
      cont.innerHTML = `<div class="muted mini" style="padding: 12px; text-align: center;">${defCmds.length === 0 ? t('plg_no_default_cmds') : t('plg_no_cmds_match')}</div>`;
      return;
    }

    cont.innerHTML = filtered.map(c => {
      const isAdded = existingNames.has(c.name.toLowerCase());
      return `
        <div style="display: flex; justify-content: space-between; align-items: center; padding: 6px 10px; background: var(--bg-card); border-radius: var(--radius-sm); border: 1px solid var(--border);">
          <div>
            <strong style="font-size: 12px; color: var(--text-main);">${escapeHtml(c.name)}</strong>
            <span class="subtle mini" style="margin-left: 6px; font-family: monospace; font-size: 10px;">${escapeHtml(c.keyCode || '')}</span>
            ${irAltBadgeHtml(c, dev.config)}
          </div>
          <div>
            ${isAdded ? `<span class="badge ok mini">${t('plg_added')}</span>` : `<button type="button" class="btn btn-xs btn-primary btn-plug-preset-add" data-name="${escapeHtml(c.name)}" data-code="${escapeHtml(c.keyCode || '')}">${t('plg_add_one')}</button>`}
          </div>
        </div>
      `;
    }).join('');

    cont.querySelectorAll('.btn-plug-preset-add').forEach(btn => {
      btn.addEventListener('click', async () => {
        const name = btn.getAttribute('data-name');
        btn.textContent = '...';
        btn.disabled = true;
        try {
          const cmdObj = defCmds.find(x => x.name === name);
          await this.client.postJson('/api/command-save',
            pluginPresetRequest(cmdObj, dev, pluginId, d => this.client.withCommandTransport(d)));
          await this.refreshData();
          const updatedDev = (this.inventory.devices || []).find(d => String(d.id) === String(dev.id));
          if (updatedDev) this.updateStudioDeviceView(updatedDev);
        } catch (err) {
          alert(t('failed_to_save', 'Failed to save: ') + err.message);
          btn.textContent = t('plg_add_one');
          btn.disabled = false;
        }
      });
    });
  }

  renderBtPresetsList(dev) {
    const cont = document.getElementById('btPresetsContainer');
    if (!cont) return;
    const filter = (document.getElementById('btPresetsFilter')?.value || '').toLowerCase().trim();
    const existingCmds = dev.commands || [];
    const existingMap = new Set(existingCmds.map(c => (typeof c === 'string' ? c : (c.name || '')).toLowerCase()));
    const existingCodes = new Set(existingCmds.map(c => (typeof c === 'string' ? '' : (c.raw || c.keyCode || '')).toUpperCase()));

    let html = '';
    let totalRendered = 0;

    BT_STANDARD_KEY_PRESETS.forEach(group => {
      const filteredKeys = group.keys.filter(k => {
        if (!filter) return true;
        return k.name.toLowerCase().includes(filter) ||
               k.desc.toLowerCase().includes(filter) ||
               (k.descKey ? t(k.descKey) : '').toLowerCase().includes(filter) ||
               k.code.toLowerCase().includes(filter);
      });

      if (filteredKeys.length === 0) return;

      html += `
        <div style="background: var(--bg-dark); border: 1px solid var(--border); border-radius: var(--radius-sm); padding: 8px 10px;">
          <div style="font-size: 11px; font-weight: 600; color: var(--text-dim); margin-bottom: 6px; text-transform: uppercase; letter-spacing: 0.5px;">${escapeHtml(group.categoryKey ? t(group.categoryKey) : group.category)}</div>
          ${group.note ? `<div class="muted mini bt-preset-note" style="font-size: 11px; margin-bottom: 6px;">${escapeHtml(group.noteKey ? t(group.noteKey) : group.note)}</div>` : ''}
          <div style="display: flex; flex-direction: column; gap: 4px;">
      `;

      filteredKeys.forEach(k => {
        totalRendered++;
        const isAdded = existingMap.has(k.name.toLowerCase()) || existingCodes.has(k.code.toUpperCase());
        html += `
          <div style="display: flex; justify-content: space-between; align-items: center; padding: 4px 8px; background: var(--bg-card); border-radius: var(--radius-sm); border: 1px solid var(--border-subtle);">
            <div style="display: flex; align-items: baseline; gap: 8px; min-width: 0;">
              <strong style="font-size: 12px; color: var(--text-main); white-space: nowrap;">${escapeHtml(k.name)}</strong>
              <span class="muted mini" style="font-size: 10px; font-family: monospace;">${escapeHtml(k.code)}</span>
              <span class="muted mini" style="font-size: 11px; text-overflow: ellipsis; overflow: hidden; white-space: nowrap;">${escapeHtml(k.descKey ? t(k.descKey) : k.desc)}</span>
            </div>
            <div style="display: flex; align-items: center; gap: 4px; flex-shrink: 0;">
              <button type="button" class="btn btn-xs btn-ghost btn-test-bt-preset" data-code="${escapeHtml(k.code)}" title="${escapeHtml(t('test_key_to_host_title'))}">▶</button>
              ${isAdded ?
                `<span class="badge subtle mini" style="font-size: 10px;">${t('badge_added')}</span>` :
                `<button type="button" class="btn btn-xs btn-primary btn-add-bt-preset" data-name="${escapeHtml(k.name)}" data-code="${escapeHtml(k.code)}">+ ${t('add')}</button>`
              }
            </div>
          </div>
        `;
      });

      html += `
          </div>
        </div>
      `;
    });

    if (totalRendered === 0) {
      cont.innerHTML = `<div class="muted mini" style="padding: 16px; text-align: center;">${t('no_matching_bt_keys')}</div>`;
      return;
    }

    cont.innerHTML = html;

    cont.querySelectorAll('.btn-test-bt-preset').forEach(btn => {
      btn.addEventListener('click', async (e) => {
        e.stopPropagation();
        const code = btn.getAttribute('data-code');
        btn.textContent = '...';
        try {
          await this.client.sendBtKey(code, 'tap', dev.bdaddr || dev.btHost || '');
          btn.textContent = '✓';
          setTimeout(() => { btn.textContent = '▶'; }, 1000);
        } catch (err) {
          alert(t('test_failed', 'Test failed: ') + err.message);
          btn.textContent = '▶';
        }
      });
    });

    cont.querySelectorAll('.btn-add-bt-preset').forEach(btn => {
      btn.addEventListener('click', async (e) => {
        e.stopPropagation();
        const name = btn.getAttribute('data-name');
        const code = btn.getAttribute('data-code');
        btn.disabled = true;
        btn.textContent = '...';
        try {
          await this.client.saveLearnedCommand({ deviceId: dev.id, name, raw: code, mode: 'raw' });
          await this.refreshData();
          this.renderIrView();
        } catch (err) {
          alert(t('add_failed', 'Add failed: ') + err.message);
          btn.disabled = false;
          btn.textContent = `+ ${t('add')}`;
        }
      });
    });
  }

  // The base topic is a setting of the Hub: read each time the MQTT panel opens
  async refreshMqttTopicPreview() {
    const st = await this.client.getMqttStatus().catch(() => null);
    this.mqttBaseTopic = st?.reportedBaseTopic || null;
    const devId = document.getElementById('manageDeviceSelect')?.value;
    const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
    if (dev) this.updateMqttTopicPreview(dev);
  }

  updateMqttTopicPreview(dev) {
    const previewEl = document.getElementById('mqttCmdTopicPreview');
    if (!previewEl) return;
    const cmdName = document.getElementById('mqttNewCmdName')?.value.trim() || '<command>';
    // without the Hub's base topic the placeholder stays, not a topic that may be wrong
    previewEl.textContent = mqttCommandTopic(dev, this.mqttBaseTopic || '{base_topic}', cmdName);
  }

  /* ---- HTTP(S) and TCP devices (payload/source/net_device.h) ---- */

  isNetDevice(dev) {
    return !!dev && !dev.plugin && (dev.type === 'HTTP' || dev.type === 'TCP');
  }

  netSelectedDevice() {
    const devs = this.inventory?.devices || [];
    // The studio's device is the one in manageDeviceSelect; selectedDeviceId
    // is the device of the Devices tab, not the studio's.
    const devId = document.getElementById('manageDeviceSelect')?.value;
    const dev = devs.find(d => String(d.id) === String(devId)) || null;
    return dev ? this.studioView(dev) : null;
  }

  netStatus(id, ok, text) {
    const el = document.getElementById(id);
    if (!el) return;
    if (!text) el.innerHTML = '';
    else if (ok) el.innerHTML = `<span style="color:var(--success)">${escapeHtml(text)}</span>`;
    else el.innerHTML = `<span style="color:var(--danger)">${escapeHtml(text)}</span>`;
  }

  renderNetPanel(dev) {
    const isHttp = dev.type === 'HTTP';
    const set = (id, v) => { const el = document.getElementById(id); if (el) el.value = v; };
    const panelKey = `${dev.id}:${dev.transport || ''}`;
    if (this._netPanelDevId !== panelKey) {
      // filled once per device (and transport): a refresh does not overwrite what is being typed
      this._netPanelDevId = panelKey;
      set('netHost', dev.netHost || '');
      set('netPort', dev.netPort > 0 ? String(dev.netPort) : '');
      set('netTimeoutMs', String(dev.netTimeoutMs || 3000));
      set('netCloseDelayMs', String(dev.tcpCloseDelayMs || 0));
      const tls = document.getElementById('netTls');
      if (tls) tls.checked = !!dev.netTls;
      set('netTlsVerify', dev.netTlsVerify || 'verify');
      set('netHeaders', (dev.httpHeaders || []).map(h => `${h.name}: ${h.value || ''}`).join('\n'));
      set('netAuthType', dev.httpAuthType || 'none');
      set('netAuthUser', dev.httpUser || '');
      set('netAuthPass', '');
      set('netAuthToken', '');
      set('netCmdName', '');
      set('netCmdMethod', 'GET');
      set('netCmdPath', '');
      set('netCmdBody', '');
      set('netCmdContentType', '');
      set('netCmdHeaders', '');
      set('netCmdPayload', '');
      set('netCmdFormat', 'text');
      this.netStatus('netConnStatus', true, '');
      this.netStatus('netCmdStatus', true, '');
    }
    const pass = document.getElementById('netAuthPass');
    if (pass) pass.placeholder = dev.hasHttpPassword ? t('keep_current_pwd_lbl') : '';
    const token = document.getElementById('netAuthToken');
    if (token) token.placeholder = dev.hasHttpToken ? t('net_keep_current_token') : '';
    const show = (id, on) => { const el = document.getElementById(id); if (el) el.style.display = on ? '' : 'none'; };
    show('netHttpOnly', isHttp);
    this._netPanelIsTcp = !isHttp;
    show('netCmdHttp', isHttp);
    show('netCmdTcp', !isHttp);
    this.updateNetPanelVisibility();
    this.bindNetPanelEvents();
  }

  updateNetPanelVisibility() {
    const show = (id, on) => { const el = document.getElementById(id); if (el) el.style.display = on ? '' : 'none'; };
    const tls = !!document.getElementById('netTls')?.checked;
    const auth = document.getElementById('netAuthType')?.value || 'none';
    show('netTlsVerifyWrap', tls);
    // plain TCP only: a TLS connection closes at once (docs/API.md 3.9)
    show('netCloseDelayWrap', !!this._netPanelIsTcp && !tls);
    show('btnNetForgetPin', tls && document.getElementById('netTlsVerify')?.value === 'pin');
    show('netAuthUserWrap', auth === 'basic');
    show('netAuthPassWrap', auth === 'basic');
    show('netAuthTokenWrap', auth === 'bearer');
  }

  bindNetPanelEvents() {
    if (this._netPanelBound) return;
    this._netPanelBound = true;
    for (const id of ['netTls', 'netTlsVerify', 'netAuthType']) {
      document.getElementById(id)?.addEventListener('change', () => this.updateNetPanelVisibility());
    }
    document.getElementById('btnNetSaveConn')?.addEventListener('click', () => this.saveNetConnection(false));
    document.getElementById('btnNetTestConn')?.addEventListener('click', () => this.saveNetConnection(true));
    document.getElementById('btnNetForgetPin')?.addEventListener('click', () => this.forgetNetPin());
    document.getElementById('btnNetSaveCmd')?.addEventListener('click', () => this.saveNetCommand(false));
    document.getElementById('btnNetTestCmd')?.addEventListener('click', () => this.saveNetCommand(true));
  }

  /* "Name: value" lines; a line without a name and a colon is an error */
  parseNetHeaders(text) {
    const out = [];
    for (const line of String(text || '').split('\n')) {
      const l = line.trim();
      if (!l) continue;
      const i = l.indexOf(':');
      if (i <= 0) throw new Error(tf('net_bad_header_line', { line: l }));
      out.push({ name: l.slice(0, i).trim(), value: l.slice(i + 1).trim() });
    }
    return out;
  }

  netTestText(r) {
    if (!r) return t('net_test_failed');
    const parts = [];
    if (r.status) parts.push(`HTTP ${r.status}`);
    if (r.error) parts.push(r.error);
    if (r.pinned) parts.push(t('net_key_pinned'));
    if (r.tlsFingerprint) parts.push(tf('net_key_fingerprint', { fp: r.tlsFingerprint.slice(0, 16) }));
    if (r.response) parts.push(r.response.slice(0, 120));
    return (r.ok ? '✓ ' : '') + (parts.join(' · ') || (r.ok ? t('net_test_ok') : t('net_test_failed')));
  }

  async saveNetConnection(andTest) {
    const dev = this.netSelectedDevice();
    if (!dev) return;
    const val = id => (document.getElementById(id)?.value || '').trim();
    try {
      const payload = {
        id: String(dev.id),
        type: dev.type,
        netHost: val('netHost'),
        netPort: Number(val('netPort') || 0),
        netTls: !!document.getElementById('netTls')?.checked,
        netTlsVerify: val('netTlsVerify') || 'verify',
        netTimeoutMs: Number(val('netTimeoutMs') || 3000)
      };
      if (dev.type === 'TCP' && !payload.netTls) {
        // with TLS the field is hidden and the stored value is left as it is
        const delay = Number(val('netCloseDelayMs') || 0);
        if (!Number.isInteger(delay) || delay < 0 || delay > 1000) throw new Error(t('net_close_delay_range'));
        payload.tcpCloseDelayMs = delay;
      }
      if (dev.type === 'HTTP') {
        payload.httpHeaders = this.parseNetHeaders(document.getElementById('netHeaders')?.value);
        payload.httpAuthType = val('netAuthType') || 'none';
        payload.httpUser = val('netAuthUser');
        // empty: the Hub keeps the stored secret (GET never returns it)
        if (val('netAuthPass')) payload.httpPassword = document.getElementById('netAuthPass').value;
        if (val('netAuthToken')) payload.httpToken = document.getElementById('netAuthToken').value;
      }
      this.netStatus('netConnStatus', true, t('net_saving'));
      // a combined device keeps the connection in its "http" / "tcp" object
      const { id: _id, type: _type, ...conn } = payload;
      const res = await this.client.saveDeviceNet(dev.combined ? { id: String(dev.id), [dev.transport]: conn } : payload);
      if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
      this._netPanelDevId = null; // refill from the saved device
      await this.refreshData();
      if (andTest) {
        this.netStatus('netConnStatus', true, t('net_testing'));
        const r = await this.client.testDeviceNet(dev.id, '', dev.combined ? dev.transport : '');
        this.netStatus('netConnStatus', !!r?.ok, this.netTestText(r));
      } else {
        this.netStatus('netConnStatus', true, '✓ ' + t('net_conn_saved'));
      }
    } catch (err) {
      this.netStatus('netConnStatus', false, tf('error_msg', { error: err.message }));
    }
  }

  async forgetNetPin() {
    const dev = this.netSelectedDevice();
    if (!dev) return;
    try {
      const r = await this.client.forgetDeviceNetPin(dev.id, dev.combined ? dev.transport : '');
      this.netStatus('netConnStatus', true, r?.removed ? t('net_pin_forgotten') : t('net_no_pin'));
    } catch (err) {
      this.netStatus('netConnStatus', false, tf('error_msg', { error: err.message }));
    }
  }

  fillNetCommand(dev, c) {
    const set = (id, v) => { const el = document.getElementById(id); if (el) el.value = v; };
    set('netCmdName', c.name || '');
    set('netCmdMethod', c.httpMethod || 'GET');
    set('netCmdPath', c.httpPath || '');
    set('netCmdBody', c.httpBody || '');
    set('netCmdContentType', c.httpContentType || '');
    set('netCmdHeaders', (c.httpHeaders || []).map(h => `${h.name}: ${h.value || ''}`).join('\n'));
    set('netCmdPayload', c.tcpPayload || '');
    set('netCmdFormat', c.tcpFormat || 'text');
    set('netCmdClass', (c.commandClass === 'repeatable' || c.commandClass === 'fire_once') ? c.commandClass : 'auto');
    this.netStatus('netCmdStatus', true, '');
    document.getElementById('netCmdName')?.focus();
  }

  async saveNetCommand(andTest) {
    const dev = this.netSelectedDevice();
    if (!dev) return;
    const val = id => document.getElementById(id)?.value || '';
    const name = val('netCmdName').trim();
    if (!name) {
      this.netStatus('netCmdStatus', false, t('net_cmd_name_required'));
      return;
    }
    const data = { deviceId: String(dev.id), name, raw: '', commandClass: val('netCmdClass') || 'auto' };
    if (dev.type === 'HTTP') {
      data.httpMethod = val('netCmdMethod') || 'GET';
      data.httpPath = val('netCmdPath').trim() || '/';
      data.httpBody = val('netCmdBody');
      data.httpContentType = val('netCmdContentType').trim();
    } else {
      data.tcpPayload = val('netCmdPayload');
      data.tcpFormat = val('netCmdFormat') || 'text';
    }
    try {
      let res;
      if (dev.type === 'HTTP') {
        // JSON: a form cannot carry the header list (an empty list removes the command's headers)
        data.httpHeaders = this.parseNetHeaders(val('netCmdHeaders'));
        res = await this.client.postJson('/api/command-save', this.client.withCommandTransport(data));
      } else {
        res = await this.client.postJson('/api/command-save', this.client.withCommandTransport(data));
      }
      if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
      await this.refreshData();
      if (andTest) {
        this.netStatus('netCmdStatus', true, t('net_testing'));
        const r = await this.client.testDeviceNet(dev.id, name);
        this.netStatus('netCmdStatus', !!r?.ok, this.netTestText(r));
      } else {
        this.netStatus('netCmdStatus', true, '✓ ' + t('net_cmd_saved'));
      }
    } catch (err) {
      this.netStatus('netCmdStatus', false, tf('error_msg', { error: err.message }));
    }
  }

  /* ---- Combined devices (payload/source/net_device.h): a transport per command ---- */

  isCombinedDevice(dev) {
    return !!dev && String(dev.type || '').toLowerCase() === 'combined';
  }

  commandPluginId(c, dev) {
    if (c?.plugin) return c.plugin;
    const raw = c?.keyCode || c?.raw || '';
    const m = /^PLUGIN:([^:]+):/i.exec(raw);
    if (m) return m[1];
    return dev?.plugin || '';
  }

  combinedPluginIds(dev) {
    if (!dev) return [];
    const ids = dev.plugins && typeof dev.plugins === 'object' ? Object.keys(dev.plugins) : [];
    if (ids.length) return ids;
    return dev.plugin ? [dev.plugin] : [];
  }

  pluginLabel(pid) {
    const p = (this.installedPlugins || []).find(x => x.id === pid);
    return p?.device_definition?.display_name || p?.name || pid || t('combined_plugin_lbl');
  }

  /* The combined device seen as a device of one of its transports (the one picked in the
     studio, else its first): the panels written for one transport (blaster, Bluetooth host, net
     connection, add-command panels) work on it unchanged. Its command list stays complete;
     combined and transport name the device and the transport. */
  studioView(dev, transport, pluginId) {
    if (!this.isCombinedDevice(dev)) return dev;
    this.studioTransports = this.studioTransports || {};
    this.studioPlugins = this.studioPlugins || {};
    const list = dev.transports && dev.transports.length ? dev.transports : ['ir'];
    const picked = this.studioTransports[String(dev.id)];
    const tr = list.includes(transport) ? transport : (list.includes(picked) ? picked : list[0]);
    const pids = this.combinedPluginIds(dev);
    const pickedPlug = this.studioPlugins[String(dev.id)];
    const pid = (tr === 'plugin')
      ? (pluginId && pids.includes(pluginId) ? pluginId : (pickedPlug && pids.includes(pickedPlug) ? pickedPlug : (pids[0] || dev.plugin || '')))
      : '';
    const plugCfg = (pid && dev.plugins?.[pid]) ? dev.plugins[pid] : dev.config;
    const types = { ir: 'IR', bt: 'BT', http: 'HTTP', tcp: 'TCP', mqtt: 'MQTT', plugin: pid ? `plugin:${pid}` : 'IR' };
    const conn = (tr === 'http' || tr === 'tcp') && dev[tr] ? dev[tr] : {};
    return {
      ...dev, ...conn,
      type: types[tr],
      plugin: pid,
      config: tr === 'plugin' ? plugCfg : dev.config,
      isBt: tr === 'bt',
      mqttEnabled: tr === 'mqtt',
      combined: dev,
      transport: tr
    };
  }

  transportLabel(tr, dev, pluginId) {
    if (tr === 'plugin') {
      return this.pluginLabel(pluginId || dev?.plugin);
    }
    return t({ ir: 'trans_ir', bt: 'trans_bt', http: 'trans_http', tcp: 'trans_tcp', mqtt: 'trans_mqtt' }[tr] || 'trans_ir');
  }

  /* The transport buttons above the add panels, and the transport list / convert button in the
     device's edit box */
  renderCombinedControls(fullDev, view) {
    const combined = this.isCombinedDevice(fullDev);
    const row = document.getElementById('combinedTransportRow');
    if (row) row.style.display = combined ? 'flex' : 'none';
    const btns = document.getElementById('combinedTransportBtns');
    if (btns && combined) {
      const pids = this.combinedPluginIds(fullDev);
      const htmlParts = [];
      for (const tr of (fullDev.transports || [])) {
        if (tr === 'plugin' && pids.length > 0) {
          for (const pid of pids) {
            const active = view.transport === 'plugin' && view.plugin === pid;
            htmlParts.push(`<button type="button" class="btn btn-xs ${active ? 'btn-primary' : 'btn-ghost'} btn-combined-tr" data-tr="plugin" data-plugin="${escapeHtml(pid)}">${escapeHtml(this.pluginLabel(pid))}</button>`);
          }
        } else {
          const active = tr === view.transport;
          htmlParts.push(`<button type="button" class="btn btn-xs ${active ? 'btn-primary' : 'btn-ghost'} btn-combined-tr" data-tr="${escapeHtml(tr)}">${escapeHtml(this.transportLabel(tr, fullDev))}</button>`);
        }
      }
      btns.innerHTML = htmlParts.join('');
      btns.querySelectorAll('.btn-combined-tr').forEach(b => b.addEventListener('click', () => {
        const tr = b.getAttribute('data-tr');
        const pid = b.getAttribute('data-plugin');
        this.studioTransports[String(fullDev.id)] = tr;
        if (tr === 'plugin' && pid) {
          this.studioPlugins = this.studioPlugins || {};
          this.studioPlugins[String(fullDev.id)] = pid;
        }
        this.updateStudioDeviceView();
      }));
    }
    const box = document.getElementById('devTransportsBox');
    if (box) box.style.display = combined ? 'block' : 'none';
    const conv = document.getElementById('devConvertCombinedBox');
    if (conv) conv.style.display = combined ? 'none' : 'block';
    if (combined) {
      const pids = this.combinedPluginIds(fullDev);
      document.querySelectorAll('.edit-tr-chk').forEach(chk => { chk.checked = (fullDev.transports || []).includes(chk.value); });
      this.fillPluginPick('editDevPluginPick', pids[0] || fullDev.plugin, false);
      this.renderPluginMultiCheck('editDevPluginsList', 'edit-plugin-chk', pids, false, () => this.saveDeviceTransports(fullDev), 'editDevPluginPick');
      const pw = document.getElementById('editDevPluginPickWrap');
      if (pw) pw.style.display = (fullDev.transports || []).includes('plugin') ? 'block' : 'none';
    }
    this.bindCombinedControls();
  }

  bindCombinedControls() {
    if (this._combinedBound) return;
    this._combinedBound = true;
    const curDev = () => (this.inventory?.devices || []).find(d => String(d.id) === String(this.selectedIrDeviceId));
    document.querySelectorAll('.edit-tr-chk').forEach(chk => chk.addEventListener('change', () => this.saveDeviceTransports(curDev())));
    document.getElementById('editDevPluginPick')?.addEventListener('change', () => this.saveDeviceTransports(curDev()));
    document.querySelectorAll('.new-tr-chk').forEach(chk => chk.addEventListener('change', () => this.updateNewDeviceTransports()));
    document.getElementById('newDevicePluginPick')?.addEventListener('change', () => this.updateNewDeviceTransports());
    document.getElementById('btnNewDeviceFromTemplate')?.addEventListener('click', () => this.openTemplatePicker());
    document.getElementById('btnTplClose')?.addEventListener('click', () => this.closeTemplatePicker());
    document.getElementById('btnTplBack')?.addEventListener('click', () => this.templateBack());
    document.getElementById('btnTplCreate')?.addEventListener('click', () => this.createDeviceFromTemplate());
    document.getElementById('tplSearch')?.addEventListener('input', () => this.renderTemplateList());
    document.getElementById('btnDevConvertCombined')?.addEventListener('click', async () => {
      const dev = curDev();
      if (!dev || !await showConfirm(t('combined_convert_confirm'), { title: t('combined_convert_btn') })) return;
      try {
        const res = await this.client.saveDeviceNet({ id: String(dev.id), type: 'Combined' });
        if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
        await this.refreshData();
        this.renderIrView(String(dev.id));
      } catch (err) {
        showToast(tf('error_msg', { error: err.message }), 'error');
      }
    });
  }

  async renderPluginMultiCheck(containerId, chkClass, selectedIds, withCatalog, onChange, legacySelectId) {
    const box = document.getElementById(containerId);
    if (!box) return;
    const legacySel = legacySelectId ? document.getElementById(legacySelectId) : null;
    if (legacySel) legacySel.style.display = 'none';
    const installed = (this.installedPlugins || []).filter(p => p.device_definition);
    let catalog = [];
    if (withCatalog && this.client?.getPluginMarketplace) {
      try {
        const res = await this.client.getPluginMarketplace();
        const list = Array.isArray(res) ? res : (res?.marketplace || res?.plugins || []);
        catalog = list.filter(p => p && p.id && p.device_definition && !installed.some(i => i.id === p.id));
      } catch (_) {}
    }
    const selSet = new Set(selectedIds || []);
    const all = [
      ...installed.map(p => ({ id: p.id, label: p.device_definition.display_name || p.name || p.id })),
      ...catalog.map(p => ({ id: p.id, label: tf('combined_plugin_install_opt', { name: p.device_definition.display_name || p.name || p.id }) }))
    ];
    box.innerHTML = all.map(p =>
      `<label class="mini" style="display:flex;gap:4px;align-items:center;margin:0;"><input type="checkbox" class="${chkClass}" value="${escapeHtml(p.id)}" ${selSet.has(p.id) ? 'checked' : ''}> <span>${escapeHtml(p.label)}</span></label>`
    ).join('');
    if (onChange) {
      box.querySelectorAll(`.${chkClass}`).forEach(chk => chk.addEventListener('change', onChange));
    }
  }

  selectedPluginIds(chkClass, selectId) {
    const chks = [...document.querySelectorAll(`.${chkClass}`)];
    if (chks.length > 0) {
      return chks.filter(c => c.checked).map(c => c.value).filter(Boolean);
    }
    const selVal = document.getElementById(selectId)?.value || '';
    return selVal ? [selVal] : [];
  }

  /* The transports ticked in the device's edit box, in the device's order (its first stays
     the default of a command that names none) */
  async saveDeviceTransports(dev) {
    if (!this.isCombinedDevice(dev)) return;
    const ticked = [...document.querySelectorAll('.edit-tr-chk')].filter(c => c.checked).map(c => c.value);
    const stat = document.getElementById('devTransportsStatus');
    if (ticked.length === 0) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(t('combined_pick_transport'))}</span>`;
      return;
    }
    const order = [...(dev.transports || []).filter(x => ticked.includes(x)), ...ticked.filter(x => !(dev.transports || []).includes(x))];
    const payload = { id: String(dev.id), transports: order };
    if (order.includes('plugin')) {
      const pids = this.selectedPluginIds('edit-plugin-chk', 'editDevPluginPick');
      if (pids.length === 0) {
        const pw = document.getElementById('editDevPluginPickWrap');
        if (pw) pw.style.display = 'block';
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(t('combined_choose_plugin'))}</span>`;
        return;
      }
      for (const pid of pids) {
        if (!await this.ensurePluginInstalled(pid)) return;
      }
      payload.plugin = pids[0];
      const pluginsMap = {};
      for (const pid of pids) {
        pluginsMap[pid] = (dev.plugins && dev.plugins[pid]) ? dev.plugins[pid] : (pid === dev.plugin && dev.config ? dev.config : {});
      }
      payload.plugins = pluginsMap;
    }
    try {
      const res = await this.client.saveDeviceNet(payload);
      if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
      if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${escapeHtml(t('combined_transports_saved'))}</span>`;
      await this.refreshData();
      this.renderIrView(String(dev.id));
    } catch (err) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  /* Plugins to pick for the plugin transport: the installed ones with a device definition and,
     with withCatalog, those of the plugin repositories (installed when the device is saved) */
  async fillPluginPick(selectId, current, withCatalog) {
    const sel = document.getElementById(selectId);
    if (!sel) return;
    const installed = (this.installedPlugins || []).filter(p => p.device_definition);
    let catalog = [];
    if (withCatalog && this.client?.getPluginMarketplace) {
      try {
        const res = await this.client.getPluginMarketplace();
        const list = Array.isArray(res) ? res : (res?.marketplace || res?.plugins || []);
        catalog = list.filter(p => p && p.id && p.device_definition && !installed.some(i => i.id === p.id));
      } catch (_) { /* offline: the installed ones only */ }
    }
    const keep = current || sel.value;
    sel.innerHTML = `<option value="">${escapeHtml(t('combined_choose_plugin'))}</option>` +
      installed.map(p => `<option value="${escapeHtml(p.id)}">${escapeHtml(p.device_definition.display_name || p.name || p.id)}</option>`).join('') +
      catalog.map(p => `<option value="${escapeHtml(p.id)}">${escapeHtml(tf('combined_plugin_install_opt', { name: p.device_definition.display_name || p.name || p.id }))}</option>`).join('');
    if (keep && [...sel.options].some(o => o.value === keep)) sel.value = keep;
  }

  /* The add-device drawer with type Combined: the transport boxes, and the plugin's settings
     when the plugin transport is ticked */
  updateNewDeviceTransports() {
    const combined = document.getElementById('newDeviceType')?.value === 'Combined';
    const wrap = document.getElementById('newDeviceTransportsWrap');
    if (wrap) wrap.style.display = combined ? 'block' : 'none';
    if (!combined) return;
    const plugTicked = !!document.querySelector('.new-tr-chk[value="plugin"]:checked');
    const pw = document.getElementById('newDevicePluginPickWrap');
    if (pw) pw.style.display = plugTicked ? 'block' : 'none';
    if (plugTicked && !this._newPluginPickFilled) {
      this._newPluginPickFilled = true;
      this.fillPluginPick('newDevicePluginPick', '', true);
      this.renderPluginMultiCheck('newDevicePluginsList', 'new-plugin-chk', [], true, () => this.updateNewDeviceTransports(), 'newDevicePluginPick');
    }
    const selPids = plugTicked ? this.selectedPluginIds('new-plugin-chk', 'newDevicePluginPick') : [];
    const pid = selPids[0] || '';
    const plugInstalled = pid && (this.installedPlugins || []).some(p => p.id === pid);
    this._newDeviceConfigFor = plugInstalled ? pid : '';
    this._newDevicePluginIds = selPids;
    // the plugin's config fields (plug_cfg_*), as for a plugin device
    this.handleDeviceTypeChanged(plugInstalled ? `plugin:${pid}` : 'Combined', true, selPids);
  }

  async submitNewCombinedDevice({ name, manufacturer, model, status }) {
    const transports = [...document.querySelectorAll('.new-tr-chk')].filter(c => c.checked).map(c => c.value);
    if (transports.length === 0) return alert(t('combined_pick_transport'));
    const pluginIds = transports.includes('plugin') ? this.selectedPluginIds('new-plugin-chk', 'newDevicePluginPick') : [];
    if (transports.includes('plugin') && pluginIds.length === 0) return alert(t('combined_choose_plugin'));
    if (!manufacturer || !model) return alert(t('name_mfr_model_required'));
    try {
      if (status) status.textContent = t('saving_new_device');
      const plugs = [];
      for (const pid of pluginIds) {
        const plug = await this.ensurePluginInstalled(pid);
        if (!plug) {
          if (status) status.textContent = '';
          return;
        }
        plugs.push({ pid, plug });
      }
      const payload = {
        name, manufacturer, model, type: 'Combined', transports,
        icon: document.getElementById('newDeviceIcon')?.value || 'tv'
      };
      const commands = [];
      if (plugs.length > 0) {
        payload.plugin = plugs[0].pid;
        payload.plugins = {};
        for (let pi = 0; pi < plugs.length; pi++) {
          const { pid, plug } = plugs[pi];
          const cfgPrefix = pi === 0 ? 'plug_cfg_' : `plug_cfg_${pid}__`;
          const cfg = {};
          for (const f of plug.device_definition?.config_fields || []) {
            // the inputs show only once the plugin is installed: else the manifest's defaults
            const inp = document.getElementById(`${cfgPrefix}${f.key}`);
            const v = inp ? inp.value : '';
            cfg[f.key] = f.type === 'number' ? Number(v || f.default || 0) : (v !== '' ? v : (f.default !== undefined ? f.default : ''));
          }
          payload.plugins[pid] = cfg;
          if (pid === plugs[0].pid) payload.config = cfg;
          for (const c of plug.device_definition?.default_commands || []) {
            commands.push(pluginCombinedCommand(c, pid));
          }
        }
      }
      if (transports.includes('mqtt')) {
        payload.mqttTopic = `{base_topic}/button/${name.toLowerCase().replace(/\s+/g, '_')}/{command}`;
        payload.mqttPulseMs = 1000;
      }
      if (commands.length) payload.commands = commands;
      const res = await this.client.saveNewDevice(payload);
      if (res && res.ok === false) throw new Error(res.error || res.message || t('failed_save_device_hub'));
      const newDevId = res?.deviceId || res?.id;
      if (status) status.innerHTML = `<span style="color:var(--success)">✓ ${t('device_created_ok')}</span>`;
      await this.refreshData();
      if (newDevId) this.selectedIrDeviceId = String(newDevId);
      this.renderIrView(newDevId);
      const box = document.getElementById('studioNewDeviceBox');
      if (box) setTimeout(() => { box.style.display = 'none'; if (status) status.textContent = ''; }, 1500);
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  /* ---- Device templates (src/device_templates.js): template text is data, always escaped ---- */

  showTemplatePane(which) {
    const pick = document.getElementById('tplPickPane');
    const setup = document.getElementById('tplSetupPane');
    if (pick) pick.style.display = which === 'pick' ? 'block' : 'none';
    if (setup) setup.style.display = which === 'setup' ? 'block' : 'none';
  }

  /* a typed secret does not stay in the hidden form */
  clearTemplateFields() {
    this._tplPaneSeq = (this._tplPaneSeq || 0) + 1;
    const fields = document.getElementById('tplFields');
    if (fields) fields.innerHTML = '';
  }

  closeTemplatePicker() {
    const m = document.getElementById('tplModal');
    if (m) m.style.display = 'none';
    this.clearTemplateFields();
  }

  templateBack() {
    this.clearTemplateFields();
    this.showTemplatePane('pick');
  }

  async openTemplatePicker() {
    const m = document.getElementById('tplModal');
    if (m) m.style.display = 'flex';
    this.showTemplatePane('pick');
    const stat = document.getElementById('tplStatus');
    if (this.templateIndex) {
      this.renderTemplateList();
      return;
    }
    if (stat) stat.textContent = t('tpl_loading');
    try {
      this.templateIndex = await fetchTemplateIndex();
      if (stat) stat.textContent = '';
      this.renderTemplateList();
    } catch (err) {
      if (stat) stat.textContent = tf('tpl_load_failed', { error: err.message });
    }
  }

  renderTemplateList() {
    const list = document.getElementById('tplList');
    if (!list) return;
    const q = (document.getElementById('tplSearch')?.value || '').toLowerCase().trim();
    const hits = (this.templateIndex || []).filter(e => !q ||
      [e.name, e.manufacturer, e.model, e.description].some(s => typeof s === 'string' && s.toLowerCase().includes(q)));
    if (hits.length === 0) {
      list.innerHTML = `<div class="muted mini" style="padding: 12px; text-align: center;">${escapeHtml(t('tpl_none'))}</div>`;
      return;
    }
    list.innerHTML = hits.map(e => `
      <button type="button" class="card btn-tpl-pick" data-id="${escapeHtml(e.id)}" style="text-align: left; padding: 8px 10px; cursor: pointer; color: var(--text-main);">
        <strong style="font-size: 13px;">${escapeHtml(e.name)}</strong>
        <span class="mini muted" style="margin-left: 6px;" translate="no">${escapeHtml((Array.isArray(e.transports) ? e.transports : []).join(' · ').toUpperCase())}</span>
        <div class="mini muted">${escapeHtml(e.description || '')}</div>
        ${e.plugin ? `<div class="mini" style="color: var(--accent);">${escapeHtml(tf('tpl_needs_plugin', { id: e.plugin }))}</div>` : ''}
      </button>`).join('');
    list.querySelectorAll('.btn-tpl-pick').forEach(b => b.addEventListener('click', () => {
      const entry = (this.templateIndex || []).find(e => e.id === b.getAttribute('data-id'));
      if (entry) this.openTemplateSetup(entry);
    }));
  }

  /* The "finish setup" pane: the template's message, its transports to tick, its fields */
  async openTemplateSetup(entry) {
    const stat = document.getElementById('tplStatus');
    let tpl;
    try {
      if (stat) stat.textContent = t('tpl_loading');
      tpl = await fetchTemplate(entry);
      if (stat) stat.textContent = '';
    } catch (err) {
      if (stat) stat.textContent = tf('tpl_load_failed', { error: err.message });
      return;
    }
    this.activeTemplate = tpl;
    this._tplPaneSeq = (this._tplPaneSeq || 0) + 1;
    const set = (id, text) => { const el = document.getElementById(id); if (el) el.textContent = text; };
    set('tplSetupName', `${tpl.name || ''} — ${tpl.model || ''}`);
    const setupMsg = typeof tpl.setup?.message === 'string' ? tpl.setup.message.trim() : '';
    set('tplSetupMessage', setupMsg);
    // the message's card has padding and a border: without a message it would be an empty box
    const msgEl = document.getElementById('tplSetupMessage');
    if (msgEl) msgEl.style.display = setupMsg ? 'block' : 'none';
    const nameEl = document.getElementById('tplDevName');
    if (nameEl) nameEl.value = this.templateDeviceName(tpl);
    const trs = document.getElementById('tplTransports');
    if (trs) {
      trs.innerHTML = templateTransports(tpl).map(x => `
        <label class="mini" style="display: flex; gap: 6px; align-items: center; margin: 0;">
          <input type="checkbox" class="tpl-tr-chk" value="${escapeHtml(x.key)}"${x.default ? ' checked' : ''}>
          <span>${escapeHtml(x.label || this.transportLabel(x.key, { plugin: x.plugin }))}</span>
        </label>`).join('');
    }
    const fields = document.getElementById('tplFields');
    if (fields) {
      fields.innerHTML = setupFields(tpl).map(f => `
        <div>
          <label for="tpl_f_${escapeHtml(f.key)}" class="mini">${escapeHtml(f.label || f.key)}${f.required ? ' *' : ''}</label>
          <input id="tpl_f_${escapeHtml(f.key)}" class="form-control form-control-sm" type="${f.type === 'number' ? 'number' : (f.type === 'password' ? 'password' : 'text')}"
                 value="${f.default !== undefined ? escapeHtml(String(f.default)) : ''}" placeholder="${escapeHtml(f.placeholder || '')}">
        </div>`).join('');
    }
    set('tplSetupStatus', '');
    this.showTemplatePane('setup');
  }

  /* The template's name, made unique among the devices ("Sonos speaker 2") */
  templateDeviceName(tpl) {
    const taken = (this.inventory?.devices || []).map(d => d.name).filter(n => typeof n === 'string');
    return uniqueDeviceName(typeof tpl.name === 'string' && tpl.name ? tpl.name : 'Device', taken);
  }

  async createDeviceFromTemplate() {
    const tpl = this.activeTemplate;
    if (!tpl) return;
    const stat = document.getElementById('tplSetupStatus');
    /* the pane may show another template (or none) by the time the Hub answers: then the
       status line and the fields are that pane's, and a failure goes to a toast */
    const seq = this._tplPaneSeq;
    const mine = () => seq === this._tplPaneSeq;
    const say = text => { if (stat && mine()) stat.textContent = text; };
    const fail = msg => {
      if (!mine()) return showToast(msg, 'error');
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(msg)}</span>`;
    };
    const picked = [...document.querySelectorAll('.tpl-tr-chk')].filter(c => c.checked).map(c => c.value);
    if (picked.length === 0) return fail(t('combined_pick_transport'));
    const typed = {};
    for (const f of setupFields(tpl)) typed[f.key] = document.getElementById(`tpl_f_${f.key}`)?.value ?? '';
    const values = setupValues(tpl, typed);
    const missing = missingSetupFields(tpl, values);
    if (missing.length) return fail(tf('tpl_field_required', { field: missing[0].label || missing[0].key }));
    const bad = badSetupFields(tpl, values);
    if (bad.length) return fail(tf('tpl_field_invalid', { field: bad[0].label || bad[0].key }));
    /* an emptied name field gives the unique default, as prefilled */
    const name = (document.getElementById('tplDevName')?.value || '').trim() || this.templateDeviceName(tpl);
    /* one request at a time: a second click made a second device (and a second plugin install) */
    if (this._tplCreating) return;
    this._tplCreating = true;
    const btn = document.getElementById('btnTplCreate');
    if (btn) btn.disabled = true;
    try {
      let pluginDef = null;
      if (picked.includes('plugin')) {
        const pid = tpl.transports.plugin?.id || '';
        /* nothing in the status line while the dialog asks; the reason stays in the pane */
        say('');
        const report = { onInstall: () => say(tf('plg_downloading_installing', { id: pid })) };
        pluginDef = await this.ensurePluginInstalled(pid, report);
        if (!pluginDef) {
          if (report.reason === 'failed') fail(tf('plg_installation_failed', { error: report.error }));
          else if (report.reason === 'not_offered') fail(tf('combined_plugin_not_found', { id: pid }));
          else say('');
          return;
        }
      }
      say(t('saving_new_device'));
      const dev = buildDeviceFromTemplate(tpl, picked, values, pluginDef, name);
      // JSON: the http / tcp connections and the command list are objects
      const res = await this.client.postJson('/api/new-device', dev);
      if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
      const newId = res?.deviceId || res?.id;
      showToast(t('tpl_created'), 'success');
      if (mine()) this.closeTemplatePicker();
      const box = document.getElementById('studioNewDeviceBox');
      if (box) box.style.display = 'none';
      await this.refreshData();
      if (newId) this.selectedIrDeviceId = String(newId);
      this.renderIrView(newId);
    } catch (err) {
      /* a 400 without a text (the Hub's {"ok":false}): say what to check */
      const d = err.data;
      const said = d && typeof d === 'object' && (d.error || d.message || d.reply);
      fail(err.status === 400 && !said ? t('tpl_hub_refused') : tf('error_msg', { error: err.message }));
    } finally {
      this._tplCreating = false;
      if (btn) btn.disabled = false;
    }
  }

  /* ---- Device Command Sequence / Macro Editor ---- */

  _macroEligibleCommands(fullDev) {
    const cmds = Array.isArray(fullDev?.commands) ? fullDev.commands : [];
    return cmds.filter(x => x && x.transport !== 'macro');
  }

  openDevMacroModal(dev, c = null) {
    const fullDev = (this.inventory?.devices || []).find(d => String(d.id) === String(dev?.combined?.id || dev?.id || this.selectedIrDeviceId)) || dev;
    if (!fullDev) return;
    const modal = document.getElementById('devMacroModal');
    if (!modal) return;
    this._macroDev = fullDev;
    document.getElementById('macroCmdDevId').value = String(fullDev.id);
    document.getElementById('macroCmdId').value = c?.id || '';
    document.getElementById('macroCmdOldName').value = c?.name || '';
    document.getElementById('macroCmdName').value = c?.name || '';
    document.getElementById('macroCmdClass').value =
      (c?.commandClass === 'repeatable' || c?.commandClass === 'fire_once') ? c.commandClass : 'auto';
    this._macroSteps = Array.isArray(c?.macroSteps)
      ? c.macroSteps.map(s => ({ ...s }))
      : [];
    if (this._macroSteps.length === 0) {
      const elig = this._macroEligibleCommands(fullDev);
      if (elig.length > 0) {
        const first = elig[0];
        this._macroSteps.push({
          type: 'command',
          command: first.name,
          ...(first.id ? { commandId: first.id } : {}),
          ...(first.transport ? { transport: first.transport } : {}),
          ...(this.commandPluginId(first, fullDev) ? { plugin: this.commandPluginId(first, fullDev) } : {}),
          hold: 0
        });
      }
    }
    const stat = document.getElementById('macroEditStatus');
    if (stat) stat.textContent = '';
    this.renderMacroStepsList();
    modal.style.display = 'flex';
  }

  addMacroStep(kind) {
    this._macroSteps = this._macroSteps || [];
    if (this._macroSteps.length >= 32) {
      return showToast(t('dev_macro_max_steps_err'), 'warning', 4000);
    }
    if (kind === 'delay') {
      this._macroSteps.push({ type: 'delay', delay: 500 });
    } else {
      const elig = this._macroEligibleCommands(this._macroDev);
      const first = elig[0];
      if (!first) {
        const stat = document.getElementById('macroEditStatus');
        if (stat) stat.textContent = t('dev_macro_need_cmd_first');
        return;
      }
      this._macroSteps.push({
        type: 'command',
        command: first.name,
        ...(first.id ? { commandId: first.id } : {}),
        ...(first.transport ? { transport: first.transport } : {}),
        ...(this.commandPluginId(first, this._macroDev) ? { plugin: this.commandPluginId(first, this._macroDev) } : {}),
        hold: 0
      });
    }
    this.renderMacroStepsList();
  }

  renderMacroStepsList() {
    const listEl = document.getElementById('macroStepsList');
    if (!listEl) return;
    const steps = this._macroSteps || [];
    const elig = this._macroEligibleCommands(this._macroDev);
    if (steps.length === 0) {
      listEl.innerHTML = `<div class="muted mini" style="padding: 12px; text-align: center;">${t('dev_macro_empty_steps')}</div>`;
      return;
    }
    listEl.innerHTML = steps.map((st, idx) => {
      const isDelay = st.type === 'delay' || (!st.command && !st.commandId && Number(st.delay) > 0);
      const navBtns = `
        <button type="button" class="btn btn-xs btn-ghost btn-macro-up" data-idx="${idx}" ${idx === 0 ? 'disabled' : ''}>▲</button>
        <button type="button" class="btn btn-xs btn-ghost btn-macro-down" data-idx="${idx}" ${idx === steps.length - 1 ? 'disabled' : ''}>▼</button>
        <button type="button" class="btn btn-xs btn-ghost btn-macro-del" data-idx="${idx}" style="color: var(--danger);">✕</button>
      `;
      if (isDelay) {
        const dval = Math.max(1, Math.min(120000, Number(st.delay) || 500));
        return `
          <div class="card" style="padding: 8px; display: flex; align-items: center; gap: 8px; background: var(--bg-soft);">
            <span class="badge subtle mini">#${idx + 1}</span>
            <strong class="mini" style="min-width: 72px;">${t('dev_macro_wait_lbl')}</strong>
            <input type="number" class="form-control form-control-sm macro-step-delay" data-idx="${idx}" value="${dval}" min="1" max="120000" step="50" style="width: 100px;">
            <span class="mini muted">${t('ms_unit')}</span>
            <div style="margin-left: auto; display: flex; gap: 4px;">${navBtns}</div>
          </div>
        `;
      }
      const optHtml = elig.map((cmdObj, ci) => {
        const plug = this.commandPluginId(cmdObj, this._macroDev);
        const trTag = cmdObj.transport ? (cmdObj.transport === 'plugin' && plug ? this.pluginLabel(plug) : cmdObj.transport.toUpperCase()) : '';
        const label = trTag ? `[${trTag}] ${cmdObj.name}` : cmdObj.name;
        const selected = (st.commandId && cmdObj.id === st.commandId) ||
          (!st.commandId && st.command === cmdObj.name && (!st.transport || st.transport === cmdObj.transport));
        return `<option value="${ci}" ${selected ? 'selected' : ''}>${escapeHtml(label)}</option>`;
      }).join('');
      const hval = Math.max(0, Math.min(10000, Number(st.hold) || 0));
      return `
        <div class="card" style="padding: 8px; display: flex; align-items: center; gap: 8px; flex-wrap: wrap;">
          <span class="badge subtle mini">#${idx + 1}</span>
          <select class="form-control form-control-sm macro-step-cmd" data-idx="${idx}" style="flex: 2; min-width: 170px;">${optHtml}</select>
          <div style="display: flex; align-items: center; gap: 4px;">
            <label class="mini muted" style="margin: 0;">${t('dev_macro_hold_lbl')}</label>
            <input type="number" class="form-control form-control-sm macro-step-hold" data-idx="${idx}" value="${hval}" min="0" max="10000" step="50" style="width: 85px;">
            <span class="mini muted">${t('ms_unit')}</span>
          </div>
          <div style="margin-left: auto; display: flex; gap: 4px;">${navBtns}</div>
        </div>
      `;
    }).join('');

    listEl.querySelectorAll('.macro-step-delay').forEach(inp => inp.addEventListener('change', (e) => {
      const i = Number(e.target.dataset.idx);
      this._macroSteps[i].delay = Math.max(1, Math.min(120000, Number(e.target.value) || 500));
    }));
    listEl.querySelectorAll('.macro-step-hold').forEach(inp => inp.addEventListener('change', (e) => {
      const i = Number(e.target.dataset.idx);
      this._macroSteps[i].hold = Math.max(0, Math.min(10000, Number(e.target.value) || 0));
    }));
    listEl.querySelectorAll('.macro-step-cmd').forEach(sel => sel.addEventListener('change', (e) => {
      const i = Number(e.target.dataset.idx);
      const cmdObj = elig[Number(e.target.value)];
      if (!cmdObj) return;
      const plug = this.commandPluginId(cmdObj, this._macroDev);
      this._macroSteps[i] = {
        type: 'command',
        command: cmdObj.name,
        ...(cmdObj.id ? { commandId: cmdObj.id } : {}),
        ...(cmdObj.transport ? { transport: cmdObj.transport } : {}),
        ...(plug ? { plugin: plug } : {}),
        hold: Number(this._macroSteps[i].hold) || 0,
        ...(this._macroSteps[i].stopOnError ? { stopOnError: true } : {})
      };
    }));
    listEl.querySelectorAll('.btn-macro-up').forEach(b => b.addEventListener('click', () => {
      const i = Number(b.dataset.idx);
      if (i > 0) {
        [this._macroSteps[i - 1], this._macroSteps[i]] = [this._macroSteps[i], this._macroSteps[i - 1]];
        this.renderMacroStepsList();
      }
    }));
    listEl.querySelectorAll('.btn-macro-down').forEach(b => b.addEventListener('click', () => {
      const i = Number(b.dataset.idx);
      if (i < this._macroSteps.length - 1) {
        [this._macroSteps[i + 1], this._macroSteps[i]] = [this._macroSteps[i], this._macroSteps[i + 1]];
        this.renderMacroStepsList();
      }
    }));
    listEl.querySelectorAll('.btn-macro-del').forEach(b => b.addEventListener('click', () => {
      const i = Number(b.dataset.idx);
      this._macroSteps.splice(i, 1);
      this.renderMacroStepsList();
    }));
  }

  _collectMacroPayload() {
    const devId = document.getElementById('macroCmdDevId')?.value || '';
    const cmdId = document.getElementById('macroCmdId')?.value || '';
    const oldName = document.getElementById('macroCmdOldName')?.value || '';
    const name = document.getElementById('macroCmdName')?.value.trim() || '';
    const commandClass = document.getElementById('macroCmdClass')?.value || 'auto';
    const steps = (this._macroSteps || []).map(st => {
      if (st.type === 'delay') {
        return { type: 'delay', delay: Math.max(1, Math.min(120000, Number(st.delay) || 500)) };
      }
      const out = { type: 'command', command: st.command };
      if (st.commandId) out.commandId = st.commandId;
      if (st.transport) out.transport = st.transport;
      if (st.plugin) out.plugin = st.plugin;
      const h = Math.max(0, Math.min(10000, Number(st.hold) || 0));
      if (h > 0) out.hold = h;
      if (st.stopOnError) out.stopOnError = true;
      return out;
    });
    return { devId, cmdId, oldName, name, commandClass, steps };
  }

  async saveDevMacro(closeOnSuccess = true) {
    const stat = document.getElementById('macroEditStatus');
    const { devId, cmdId, oldName, name, commandClass, steps } = this._collectMacroPayload();
    if (!name) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${t('enter_cmd_name')}</span>`;
      return null;
    }
    if (!steps.length) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${t('dev_macro_empty_steps')}</span>`;
      return null;
    }
    if (stat) stat.textContent = t('saving_changes');
    const payload = {
      deviceId: String(devId),
      name,
      ...(oldName ? { oldName } : {}),
      ...(cmdId ? { commandId: cmdId } : {}),
      transport: 'macro',
      commandClass,
      macroSteps: steps
    };
    const res = await this.client.postJson('/api/command-save', payload);
    if (res && res.ok === false) throw new Error(res.error || t('failed_save_device_hub'));
    if (res?.commandId) {
      const cidEl = document.getElementById('macroCmdId');
      if (cidEl) cidEl.value = res.commandId;
    }
    const oldEl = document.getElementById('macroCmdOldName');
    if (oldEl) oldEl.value = name;
    await this.refreshData();
    this.renderIrView(devId);
    if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('saved_status')}</span>`;
    if (closeOnSuccess) {
      setTimeout(() => {
        const modal = document.getElementById('devMacroModal');
        if (modal) modal.style.display = 'none';
      }, 450);
    }
    return { devId, name, commandId: res?.commandId || cmdId };
  }

  async testDevMacro() {
    const stat = document.getElementById('macroEditStatus');
    try {
      const saved = await this.saveDevMacro(false);
      if (!saved) return;
      if (stat) stat.textContent = t('testing_signal');
      const opts = { transport: 'macro' };
      if (saved.commandId) opts.commandId = saved.commandId;
      await this.client.sendCommand(saved.devId, saved.name, 'tap', opts);
      if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('blasted_successfully')}</span>`;
    } catch (err) {
      if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
    }
  }

}
