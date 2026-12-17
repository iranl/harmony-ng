import { HarmonyClient } from '../api.js';
import { otaSource, setOtaSource } from '../update_source.js';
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
import { wifiPassphraseError } from './form_limits.js';
import { HarmonyAppRemotesRf } from './app_remotes_rf.js';
import { copyText } from '../clipboard.js';

export class HarmonyAppSettingsSystem extends HarmonyAppRemotesRf {
  setMqttBadge(st) {
    const badge = document.getElementById('mqttConnBadge');
    if (!badge || !st) return;
    badge.className = `badge ${st.connected ? 'ok' : 'bad'}`;
    badge.textContent = st.connected ? t('connected') : (st.enabled ? t('disconnected') : t('disabled'));
  }

  // The MQTT status badge only (a language change: the form keeps what was typed)
  async refreshMqttStatus() {
    try {
      this.setMqttBadge(await this.client.getMqttStatus());
    } catch (err) {
      const badge = document.getElementById('mqttConnBadge');
      if (badge) badge.textContent = t('offline');
    }
  }

  async loadMqttView() {
    const badge = document.getElementById('mqttConnBadge');
    try {
      const st = await this.client.getMqttStatus();
      this.setMqttBadge(st);
      if (st.config) {
        document.getElementById('mqttEnabled').checked = Boolean(st.config.enabled);
        document.getElementById('mqttHost').value = st.config.host || '';
        document.getElementById('mqttPort').value = st.config.port || 1883;
        document.getElementById('mqttUsername').value = st.config.username || '';
        document.getElementById('mqttBaseTopic').value = st.config.baseTopic || 'harmony/hub';
        document.getElementById('mqttClientId').value = st.config.clientId || '';
        const discEl = document.getElementById('mqttDiscoveryPrefix');
        if (discEl) discEl.value = st.config.discoveryPrefix || 'homeassistant';
        const haEl = document.getElementById('mqttHaDiscovery');
        if (haEl) haEl.checked = st.config.haDiscovery !== false;
      }
    } catch (err) {
      if (badge) badge.textContent = t('offline');
    }

    await this.loadHaActionHelper().catch(() => {});
  }

  async loadHaActionHelper() {
    const devSelect = document.getElementById('haHelperDevice');
    if (!devSelect) return;

    if (!this.haHelperQueue) {
      this.haHelperQueue = [];
    }

    if (!this.inventory || !this.inventory.devices || !this.inventory.devices.length) {
      try {
        this.inventory = await this.client.getInventory();
      } catch (e) {
        this.inventory = { devices: [] };
      }
    }

    const devs = this.inventory?.devices || [];
    const prevDevVal = devSelect.value;
    devSelect.innerHTML = devs.map(d => `<option value="${this.escapeHtml(d.id)}">${this.escapeHtml(tf('device_option_label', { name: d.name || tf('device_n', { id: d.id }), id: d.id }))}</option>`).join('');

    if (prevDevVal && devs.some(d => String(d.id) === String(prevDevVal))) {
      devSelect.value = prevDevVal;
    } else if (devs.length > 0) {
      devSelect.value = String(devs[0].id);
    }

    await this.updateHaHelperCommandsDropdown();
    this.renderHaHelperQueue();
    this.updateHaActionYaml();
  }

  async updateHaHelperCommandsDropdown() {
    const devSelect = document.getElementById('haHelperDevice');
    const cmdSelect = document.getElementById('haHelperCommandSelect');
    if (!devSelect || !cmdSelect) return;

    const devId = devSelect.value;
    if (!devId) {
      cmdSelect.innerHTML = `<option value="">${t('no_device_selected')}</option>`;
      return;
    }

    let cmds = this.deviceCommandsMap ? this.deviceCommandsMap[devId] : null;
    if (!cmds || !cmds.length) {
      const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
      if (dev && Array.isArray(dev.commands) && dev.commands.length) {
        cmds = dev.commands;
      } else {
        try {
          cmds = await this.client.getDeviceCommands(devId);
        } catch {
          cmds = [];
        }
      }
      if (!this.deviceCommandsMap) this.deviceCommandsMap = {};
      this.deviceCommandsMap[devId] = cmds || [];
    }

    if (!cmds || !cmds.length) {
      cmdSelect.innerHTML = `<option value="">${t('no_commands_available')}</option>`;
      return;
    }

    cmdSelect.innerHTML = cmds.map(c => {
      const name = typeof c === 'string' ? c : (c.name || c.Name || '');
      return `<option value="${this.escapeHtml(name)}">${this.escapeHtml(name)}</option>`;
    }).filter(opt => !opt.includes('value=""')).join('');
  }

  renderHaHelperQueue() {
    const container = document.getElementById('haHelperCmdQueue');
    const countEl = document.getElementById('haHelperCmdCount');
    if (!container) return;

    const queue = this.haHelperQueue || [];
    if (countEl) countEl.textContent = queue.length;

    if (!queue.length) {
      container.innerHTML = `<div class="muted mini" style="text-align: center; padding: 10px;">${escapeHtml(t('no_commands_added_yet'))}</div>`;
      return;
    }

    container.innerHTML = queue.map((cmd, idx) => `
      <div style="display: flex; justify-content: space-between; align-items: center; padding: 4px 8px; background: var(--bg-card); border-radius: var(--radius-sm); margin-bottom: 4px; border: 1px solid var(--border); font-size: 12px;">
        <div style="display: flex; align-items: center; gap: 8px;">
          <span style="font-family: monospace; color: var(--text-muted); font-size: 11px;">#${idx + 1}</span>
          <strong style="color: var(--text-main);">${this.escapeHtml(cmd)}</strong>
        </div>
        <div style="display: flex; gap: 4px; align-items: center;">
          <button type="button" class="btn btn-xs btn-ghost btn-ha-cmd-up" data-idx="${idx}" ${idx === 0 ? 'disabled style="opacity:0.3"' : ''} title="${escapeHtml(t('move_up'))}">▲</button>
          <button type="button" class="btn btn-xs btn-ghost btn-ha-cmd-down" data-idx="${idx}" ${idx === queue.length - 1 ? 'disabled style="opacity:0.3"' : ''} title="${escapeHtml(t('move_down'))}">▼</button>
          <button type="button" class="btn btn-xs btn-ghost btn-ha-cmd-del" data-idx="${idx}" style="color: var(--danger);" title="${escapeHtml(t('remove_btn'))}">✕</button>
        </div>
      </div>
    `).join('');

    container.querySelectorAll('.btn-ha-cmd-up').forEach(btn => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const idx = Number(btn.getAttribute('data-idx'));
        if (idx > 0) {
          const item = this.haHelperQueue.splice(idx, 1)[0];
          this.haHelperQueue.splice(idx - 1, 0, item);
          this.renderHaHelperQueue();
          this.updateHaActionYaml();
        }
      });
    });

    container.querySelectorAll('.btn-ha-cmd-down').forEach(btn => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const idx = Number(btn.getAttribute('data-idx'));
        if (idx < this.haHelperQueue.length - 1) {
          const item = this.haHelperQueue.splice(idx, 1)[0];
          this.haHelperQueue.splice(idx + 1, 0, item);
          this.renderHaHelperQueue();
          this.updateHaActionYaml();
        }
      });
    });

    container.querySelectorAll('.btn-ha-cmd-del').forEach(btn => {
      btn.addEventListener('click', (e) => {
        e.stopPropagation();
        const idx = Number(btn.getAttribute('data-idx'));
        this.haHelperQueue.splice(idx, 1);
        this.renderHaHelperQueue();
        this.updateHaActionYaml();
      });
    });
  }

  updateHaActionYaml() {
    const previewEl = document.getElementById('haHelperYamlPreview');
    if (!previewEl) return;

    const devSelect = document.getElementById('haHelperDevice');
    const devId = devSelect?.value;
    const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
    const devName = dev?.name || dev?.id || 'Target Device';
    const targetDevId = dev?.id ? String(dev.id) : (devId ? String(devId) : '');

    const queue = this.haHelperQueue || [];
    const delayVal = parseFloat(document.getElementById('haHelperDelay')?.value);
    const holdVal = parseFloat(document.getElementById('haHelperHold')?.value);
    const repeatsVal = parseInt(document.getElementById('haHelperRepeats')?.value, 10);
    const useAutomationIndent = document.getElementById('haHelperIndentCheck')?.checked;
    const useDeviceId = document.getElementById('haHelperUseIdCheck') ? document.getElementById('haHelperUseIdCheck').checked : true;

    const p0 = useAutomationIndent ? '      ' : '';
    const p1 = useAutomationIndent ? '        ' : '  ';
    const p2 = `${p1}  `;
    const p3 = `${p2}  `;

    const lines = [];
    lines.push(`${p0}- action: script.harmony_send_command`);
    lines.push(`${p1}data:`);
    if (useDeviceId && targetDevId) {
      lines.push(`${p2}device_id: "${targetDevId}"  # ${devName}`);
    } else {
      lines.push(`${p2}device: "${devName}"`);
    }

    if (queue.length === 0) {
      lines.push(`${p2}command:`);
      lines.push(`${p3}- # Pick a command above and click "+ Add"`);
    } else {
      lines.push(`${p2}command:`);
      queue.forEach(cmd => {
        lines.push(`${p3}- ${cmd}`);
      });
    }

    if (!isNaN(delayVal) && delayVal >= 0) {
      lines.push(`${p2}delay_secs: ${delayVal}`);
    }
    if (!isNaN(holdVal) && holdVal >= 0) {
      lines.push(`${p2}hold_secs: ${holdVal}`);
    }
    if (!isNaN(repeatsVal) && repeatsVal > 1) {
      lines.push(`${p2}num_repeats: ${repeatsVal}`);
    }

    previewEl.textContent = lines.join('\n');
  }

  async copyHaActionYaml() {
    const previewEl = document.getElementById('haHelperYamlPreview');
    const statusEl = document.getElementById('haHelperActionStatus');
    const copyBtn = document.getElementById('btnHaHelperCopy');
    if (!previewEl || !previewEl.textContent) return;

    try {
      if (!(await copyText(previewEl.textContent))) throw new Error('clipboard unavailable');
      if (copyBtn) copyBtn.textContent = `✓ ${t('copied_excl')}`;
      if (statusEl) statusEl.innerHTML = `<span style="color:var(--success)">${t('copied_to_clipboard')}</span>`;
      setTimeout(() => {
        if (copyBtn) copyBtn.textContent = t('copy_yaml_btn');
        if (statusEl) statusEl.textContent = '';
      }, 2000);
    } catch (err) {
      if (statusEl) statusEl.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('copy_failed_error', { error: err.message }))}</span>`;
    }
  }

  async testHaActionSequence() {
    const devSelect = document.getElementById('haHelperDevice');
    const devId = devSelect?.value;
    const queue = this.haHelperQueue || [];
    const statusEl = document.getElementById('haHelperActionStatus');
    const testBtn = document.getElementById('btnHaHelperTest');

    if (!devId) {
      if (statusEl) statusEl.textContent = t('select_device_first_short');
      return;
    }
    if (!queue.length) {
      if (statusEl) statusEl.textContent = t('add_commands_first');
      return;
    }

    const delaySecs = parseFloat(document.getElementById('haHelperDelay')?.value) || 0.4;
    const repeats = parseInt(document.getElementById('haHelperRepeats')?.value, 10) || 1;

    if (testBtn) testBtn.disabled = true;
    if (statusEl) statusEl.textContent = t('running_sequence');

    try {
      for (let r = 0; r < repeats; r++) {
        for (let i = 0; i < queue.length; i++) {
          const cmd = queue[i];
          if (statusEl) {
            statusEl.textContent = repeats > 1
              ? tf('seq_progress_rep', { rep: r + 1, reps: repeats, cmd: i + 1, cmds: queue.length, name: cmd })
              : tf('seq_progress', { cmd: i + 1, cmds: queue.length, name: cmd });
          }
          await this.client.sendCommand(devId, cmd);
          if (i < queue.length - 1 || r < repeats - 1) {
            await new Promise(res => setTimeout(res, Math.max(50, delaySecs * 1000)));
          }
        }
      }
      if (statusEl) statusEl.innerHTML = `<span style="color:var(--success)">✓ ${t('test_completed')}</span>`;
    } catch (err) {
      if (statusEl) statusEl.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    } finally {
      if (testBtn) testBtn.disabled = false;
      setTimeout(() => {
        if (statusEl) statusEl.textContent = '';
      }, 4000);
    }
  }

  async saveMqttSettings() {
    const status = document.getElementById('mqttSaveStatus');
    const data = {
      enabled: document.getElementById('mqttEnabled')?.checked ? 1 : 0,
      host: document.getElementById('mqttHost')?.value.trim(),
      port: Number(document.getElementById('mqttPort')?.value) || 1883,
      username: document.getElementById('mqttUsername')?.value.trim(),
      password: document.getElementById('mqttPassword')?.value,
      baseTopic: document.getElementById('mqttBaseTopic')?.value.trim(),
      clientId: document.getElementById('mqttClientId')?.value.trim(),
      discoveryPrefix: document.getElementById('mqttDiscoveryPrefix')?.value.trim() || 'homeassistant',
      haDiscovery: document.getElementById('mqttHaDiscovery')?.checked ? 1 : 0
    };

    try {
      if (status) status.textContent = t('saving_mqtt_settings');
      await this.client.saveMqtt(data);
      if (status) status.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  /* -------------------------------------------------------------
   * 10. Network View (Wi-Fi & Ethernet)
   * ------------------------------------------------------------- */
  // The network status (connection, interface, IP, Ethernet and Wi-Fi state, ifconfig):
  // drawn after a load and after a language change; the forms are not touched
  renderNetworkStatus(st) {
    // Active Connection & Interface
    const setText = (id, text) => { const e = document.getElementById(id); if (e) e.textContent = text; };
    setText('netConnType', st.connection_type || t('unknown'));
    const activeIfEl = document.getElementById('netActiveIf');
    if (activeIfEl) {
      if (st.eth_present && st.wifi_connected) {
        const isEthActive = (st.active_interface === st.eth_interface) || (st.mode === 'ethernet');
        if (isEthActive) {
          activeIfEl.textContent = tf('net_if_eth_active_wifi_standby', { iface: st.active_interface });
        } else {
          activeIfEl.textContent = (st.eth_carrier)
            ? tf('net_if_wifi_active_eth_linking', { iface: st.active_interface })
            : tf('net_if_wifi_active_eth_standby', { iface: st.active_interface });
        }
      } else {
        activeIfEl.textContent = st.active_interface || t('net_none_lc');
      }
    }

    // IP Address
    const ipEl = document.getElementById('netIp');
    if (ipEl) {
      if (st.eth_ip && st.wifi_ip && st.eth_ip === st.wifi_ip) {
        ipEl.textContent = tf('net_ip_unified', { ip: st.ip });
      } else if (st.eth_ip && st.wifi_ip) {
        ipEl.textContent = `${st.ip} (Eth: ${st.eth_ip} | Wi-Fi: ${st.wifi_ip})`;
      } else {
        ipEl.textContent = st.ip || t('val_none');
      }
    }
    setText('netMask', st.netmask || '-');
    setText('netGw', st.gateway || '-');
    setText('netMac', st.mac || '-');

    // USB Controller Mode
    const usbEl = document.getElementById('netUsbMode');
    if (usbEl) {
      if (st.eth_onboard) {
        usbEl.innerHTML = `<span style="color:var(--success); font-weight:600;">${t('net_usb_gadget_native')}</span>`;
      } else {
        usbEl.innerHTML = st.usb_host_mode
          ? `<span style="color:var(--success); font-weight:600;">${t('net_usb_host_mode')}</span>`
          : `<span style="color:var(--text-muted);">${t('net_usb_gadget_console')}</span>`;
      }
    }

    // Ethernet Adapter Status
    const ethEl = document.getElementById('netEthStatus');
    if (ethEl) {
      if (st.eth_present) {
        const ifStr = st.eth_interface ? ` [${st.eth_interface}]` : '';
        const devType = st.eth_onboard ? t('net_eth_onboard_poe') : '100Base-TX';
        if (st.eth_carrier) {
          const ipStr = escapeHtml(st.eth_ip ? ` (IP: ${st.eth_ip})` : ` ${t('net_acquiring_ip')}`);
          ethEl.innerHTML = `<span style="color:var(--success); font-weight:600;">${escapeHtml(tf('net_eth_connected_link', { type: devType }) + ifStr)}</span>${ipStr}`;
        } else {
          const devLabel = st.eth_onboard ? t('net_eth_onboard_port') : t('net_adapter_detected');
          ethEl.innerHTML = `<span style="color:var(--warning);">${escapeHtml(devLabel)}${escapeHtml(ifStr)} ${escapeHtml(t('net_cable_unplugged'))}</span>`;
        }
      } else {
        ethEl.innerHTML = `<span style="color:var(--text-muted);">${t('net_not_detected')}</span>`;
      }
    }

    // Wi-Fi Status
    const wifiEl = document.getElementById('netWifiStatus');
    if (wifiEl) {
      if (st.wifi_connected) {
        const ssidStr = st.wifi_ssid ? ` [${st.wifi_ssid}]` : '';
        const ipStr = st.wifi_ip ? ` (IP: ${st.wifi_ip})` : '';
        wifiEl.innerHTML = `<span style="color:var(--success); font-weight:600;">${escapeHtml(t('connected') + ssidStr)}</span>${escapeHtml(ipStr)}`;
      } else {
        wifiEl.innerHTML = `<span style="color:var(--danger);">${t('disconnected')}</span>`;
      }
    }

    const ifcPre = document.getElementById('netIfconfigPre');
    if (ifcPre) {
      ifcPre.textContent = st.ifconfig ? st.ifconfig.trim() : t('no_ifconfig_output');
    }
  }

  async refreshNetworkStatus() {
    try {
      this.renderNetworkStatus(await this.client.getNetworkStatus());
    } catch (err) {
      console.warn('Network status error:', err);
    }
  }

  async loadNetworkView() {
    try {
      const [st, sys] = await Promise.all([
        this.client.getNetworkStatus().catch(() => ({})),
        this.client.getSystemInfo().catch(() => ({}))
      ]);

      this.renderNetworkStatus(st);
      this.renderWifiFallbacks(st.wifi_fallbacks);

      const countrySel = document.getElementById('wifiCountrySelect');
      if (countrySel) {
        if (st.wifi_country !== undefined) {
          const cc = String(st.wifi_country || '').toUpperCase();
          if (cc && !Array.from(countrySel.options).some((o) => o.value === cc)) {
            const opt = document.createElement('option');
            opt.value = cc;
            opt.textContent = cc;
            countrySel.appendChild(opt);
          }
          countrySel.value = cc;
          countrySel.dataset.loaded = '1';
        } else {
          countrySel.dataset.loaded = '';
        }
      }

      // Pre-fill Ethernet & IP configuration form
      if (st.config) {
        const modeSel = document.getElementById('ethModeSelect');
        if (modeSel && st.config.eth_mode) {
          modeSel.value = st.config.eth_mode;
          const staticFields = document.getElementById('ethStaticFields');
          if (staticFields) staticFields.style.display = (st.config.eth_mode === 'static') ? 'block' : 'none';
        }
        if (st.config.eth_ip && document.getElementById('ethIp')) document.getElementById('ethIp').value = st.config.eth_ip;
        if (st.config.eth_netmask && document.getElementById('ethNetmask')) document.getElementById('ethNetmask').value = st.config.eth_netmask;
        if (st.config.eth_gateway && document.getElementById('ethGateway')) document.getElementById('ethGateway').value = st.config.eth_gateway;
        if (st.config.eth_dns && document.getElementById('ethDns')) document.getElementById('ethDns').value = st.config.eth_dns;
        // Wi-Fi setup over USB: on unless the Hub says it is off. Marked as loaded, so a save
        // sends it only when the stored value was read (a failed load must not turn it back on)
        const usbToggle = document.getElementById('usbWifiSetupToggle');
        if (usbToggle && typeof st.config.usb_wifi_setup === 'boolean') {
          usbToggle.checked = st.config.usb_wifi_setup;
          usbToggle.dataset.loaded = '1';
        }
      }
      // USB Wi-Fi adapter (Linux 6.18 system only: an older Hub does not report the switch). The
      // page stays when another Hub is picked: hidden again, and not sent, for a Hub without it.
      const adpToggle = document.getElementById('usbWifiAdapterToggle');
      const adpBlock = document.getElementById('usbWifiAdapterBlock');
      const adpState = document.getElementById('usbWifiAdapterState');
      if (adpToggle && st.config && typeof st.config.usb_wifi_adapter === 'boolean') {
        adpToggle.checked = st.config.usb_wifi_adapter;
        adpToggle.dataset.loaded = '1';
        if (adpBlock) adpBlock.style.display = '';
        if (adpState) {
          adpState.textContent = st.wifi_usb_adapter
            ? t('usb_wifi_adapter_in_use')
            : (st.config.usb_wifi_adapter ? t('usb_wifi_adapter_not_found') : '');
        }
      } else {
        if (adpToggle) adpToggle.dataset.loaded = '';
        if (adpBlock) adpBlock.style.display = 'none';
        if (adpState) adpState.textContent = '';
      }
      this.refreshUsbWifiPackage();

      // Ensure IP assignment mode select toggles static fields
      const modeSel = document.getElementById('ethModeSelect');
      if (modeSel && !modeSel._hasChangeAttached) {
        modeSel._hasChangeAttached = true;
        modeSel.addEventListener('change', () => {
          const sf = document.getElementById('ethStaticFields');
          if (sf) sf.style.display = (modeSel.value === 'static') ? 'block' : 'none';
        });
      }

      const netPre = document.getElementById('sysNetInfoPre');
      if (netPre && sys && sys.network_details) {
        netPre.textContent = sys.network_details.trim();
      }
    } catch (err) {
      console.warn('Network status error:', err);
    }
  }

  /* The networks kept after the Hub's own one, each with a Forget button (POST /api/wifi-forget).
   * list null: the Hub does not report them (older firmware: a save replaces the network), so
   * the hint that the previous network is kept is hidden too. */
  renderWifiFallbacks(list) {
    const hint = document.getElementById('wifiPreviousKept');
    if (hint) hint.style.display = Array.isArray(list) ? '' : 'none';
    const block = document.getElementById('wifiFallbacksBlock');
    const box = document.getElementById('wifiFallbacksList');
    if (!block || !box) return;
    const names = Array.isArray(list) ? list : [];
    box.textContent = '';
    block.style.display = names.length ? '' : 'none';
    names.forEach(ssid => {
      const row = document.createElement('div');
      row.style.cssText = 'display: flex; align-items: center; gap: 8px;';
      const name = document.createElement('span');
      name.textContent = ssid;
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'btn btn-xs btn-secondary';
      btn.textContent = t('wifi_forget_btn');
      btn.addEventListener('click', () => this.forgetWifiNetwork(ssid));
      row.appendChild(name);
      row.appendChild(btn);
      box.appendChild(row);
    });
  }

  async forgetWifiNetwork(ssid) {
    if (!await showConfirm(tf('wifi_forget_confirm', { ssid }), { title: t('wifi_fallbacks_lbl'), okText: t('wifi_forget_btn') })) return;
    const status = document.getElementById('wifiSaveStatus');
    try {
      await this.client.forgetWifi(ssid);
      if (status) status.textContent = tf('wifi_forgotten', { ssid });
      const st = await this.client.getNetworkStatus();
      this.renderWifiFallbacks(st.wifi_fallbacks);
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  async saveEthernetConfig(applyMode = 'save') {
    const status = document.getElementById('ethSaveStatus');
    const data = {
      apply: applyMode,
      eth_enabled: 1,
      eth_fallback_wifi: 1,
      eth_mode: document.getElementById('ethModeSelect')?.value || 'dhcp',
      eth_ip: document.getElementById('ethIp')?.value.trim(),
      eth_netmask: document.getElementById('ethNetmask')?.value.trim(),
      eth_gateway: document.getElementById('ethGateway')?.value.trim(),
      eth_dns: document.getElementById('ethDns')?.value.trim()
    };
    const usbToggle = document.getElementById('usbWifiSetupToggle');
    if (usbToggle && usbToggle.dataset.loaded === '1') data.usb_wifi_setup = usbToggle.checked ? 1 : 0;
    const adpToggle = document.getElementById('usbWifiAdapterToggle');
    if (adpToggle && adpToggle.dataset.loaded === '1') data.usb_wifi_adapter = adpToggle.checked ? 1 : 0;
    try {
      if (status) status.textContent = t('saving_ip_settings');
      const res = await this.client.saveEthernet(data);
      if (status) status.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
      // the adapter switch on: the Hub installs the usb-wifi package in the background
      if (res && res.package_install) this.refreshUsbWifiPackage();
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  escapeHtml(str) {
    if (!str) return '';
    return String(str)
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  async scanWifiNetworks() {
    const btn = document.getElementById('btnWifiScan');
    const btnText = document.getElementById('btnWifiScanText');
    const dropdown = document.getElementById('wifiScanDropdown');
    const status = document.getElementById('wifiSaveStatus');
    if (!dropdown) return;

    const originalText = btnText ? btnText.textContent : t('scan_networks');
    if (btn) btn.disabled = true;
    if (btnText) btnText.textContent = t('scanning_ellipsis');
    if (status) status.innerHTML = `<span class="subtle">${t('scanning_channels')}</span>`;

    try {
      const res = await this.client.scanWifi();
      const networks = (res && res.networks) ? res.networks : [];
      if (networks.length === 0) {
        dropdown.innerHTML = `<div style="padding:12px; font-size:12px; color:var(--text-dim); text-align:center;">${t('no_networks_found')}</div>`;
        dropdown.style.display = 'block';
        if (status) status.textContent = '';
        return;
      }

      let html = '';
      networks.forEach(net => {
        const rawSsid = net.ssid || '';
        const safeSsid = this.escapeHtml(rawSsid);
        const sig = Number(net.signal) || -80;
        let bars = '●○○○';
        if (sig >= -55) bars = '●●●●';
        else if (sig >= -68) bars = '●●●○';
        else if (sig >= -78) bars = '●●○○';

        const secBadge = this.escapeHtml(net.security || 'WPA2');
        const isOpen = secBadge.toLowerCase() === 'open';

        html += `
          <div class="wifi-scan-item" data-ssid="${safeSsid}" data-open="${isOpen ? 1 : 0}">
            <div class="wifi-scan-info">
              <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" style="flex-shrink:0; color:var(--accent);">
                <path d="M5 12.55a11 11 0 0 1 14.08 0M1.42 9a16 16 0 0 1 21.16 0M8.53 16.11a6 6 0 0 1 6.95 0M12 20h.01"/>
              </svg>
              <span class="wifi-scan-ssid">${safeSsid}</span>
            </div>
            <div class="wifi-scan-meta">
              <span class="wifi-scan-badge">${secBadge}</span>
              <span class="wifi-scan-signal" title="${this.escapeHtml(tf('wifi_signal_title', { signal: sig, channel: net.channel || '?' }))}">${bars}</span>
            </div>
          </div>
        `;
      });

      dropdown.innerHTML = html;
      dropdown.style.display = 'block';
      if (status) status.textContent = '';

      dropdown.querySelectorAll('.wifi-scan-item').forEach(item => {
        item.addEventListener('click', () => {
          const ssid = item.getAttribute('data-ssid');
          const isOpen = item.getAttribute('data-open') === '1';
          const input = document.getElementById('wifiSsidInput');
          if (input) {
            input.value = ssid;
            input.dispatchEvent(new Event('input', { bubbles: true }));
          }
          const openChk = document.getElementById('wifiOpen');
          if (openChk) openChk.checked = isOpen;

          const passInput = document.getElementById('wifiPskInput');
          if (passInput) {
            if (isOpen) {
              passInput.value = '';
              passInput.disabled = true;
            } else {
              passInput.disabled = false;
              passInput.focus();
            }
          }
          dropdown.style.display = 'none';
        });
      });
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('b25_scan_error', { error: err.message }))}</span>`;
    } finally {
      if (btn) btn.disabled = false;
      if (btnText) btnText.textContent = originalText;
    }
  }

  async applyWifiCountry() {
    const countrySel = document.getElementById('wifiCountrySelect');
    const status = document.getElementById('wifiSaveStatus');
    const btn = document.getElementById('btnWifiCountryApply');
    if (!countrySel) return;
    if (btn) btn.disabled = true;
    try {
      if (status) status.innerHTML = `<span class="subtle">${t('wifi_country_saving')}</span>`;
      const res = await this.client.setWifiCountry(countrySel.value);
      if (res && res.ok === false) {
        throw new Error(res.error || t('failed_save_wifi'));
      }
      countrySel.dataset.loaded = '1';
      if (status) status.innerHTML = `<span style="color:var(--success); font-weight:600;">${t('wifi_country_saved')}</span>`;
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger); font-weight:600;">${escapeHtml(err.message)}</span>`;
    } finally {
      if (btn) btn.disabled = false;
    }
  }

  async testWifiConfig() {
    const status = document.getElementById('wifiSaveStatus');
    const ssid = document.getElementById('wifiSsidInput')?.value.trim();
    if (!ssid) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${t('enter_ssid_first')}</span>`;
      return;
    }

    const data = {
      ssid: ssid,
      password: document.getElementById('wifiPskInput')?.value,
      keep_password: document.getElementById('wifiKeepPass')?.checked ? 1 : 0,
      hidden: document.getElementById('wifiHidden')?.checked ? 1 : 0,
      open: document.getElementById('wifiOpen')?.checked ? 1 : 0
    };
    const countrySel = document.getElementById('wifiCountrySelect');
    if (countrySel && countrySel.dataset.loaded === '1') {
      data.country = countrySel.value;
    }
    const passError = wifiPassphraseError(data.password, { open: data.open });
    if (passError) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${passError}</span>`;
      return;
    }

    const testBtn = document.getElementById('btnWifiTest');
    if (testBtn) testBtn.disabled = true;

    try {
      if (status) status.innerHTML = `<span class="subtle">${t('testing_wifi')}</span>`;
      const res = await this.client.testWifi(data);
      if (res && res.ok) {
        if (status) status.innerHTML = `<span style="color:var(--success); font-weight:600;">${t('conn_test_passed')}</span>`;
      } else {
        const errMsg = (res && res.error) ? res.error : t('conn_test_failed');
        if (status) status.innerHTML = `<span style="color:var(--danger); font-weight:600;">${errMsg}</span>`;
      }
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger); font-weight:600;">${escapeHtml(tf('test_failed_error', { error: err.message }))}</span>`;
    } finally {
      if (testBtn) testBtn.disabled = false;
    }
  }

  async saveWifiConfig(applyMode = 'save') {
    const status = document.getElementById('wifiSaveStatus');
    const ssid = document.getElementById('wifiSsidInput')?.value.trim();
    if (!ssid) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${t('enter_ssid')}</span>`;
      return;
    }

    const data = {
      apply: applyMode,
      ssid: ssid,
      password: document.getElementById('wifiPskInput')?.value,
      keep_password: document.getElementById('wifiKeepPass')?.checked ? 1 : 0,
      hidden: document.getElementById('wifiHidden')?.checked ? 1 : 0,
      open: document.getElementById('wifiOpen')?.checked ? 1 : 0
    };
    const isApplying = (applyMode === 'reconfigure' || applyMode === 'reboot' || applyMode === 'apply');
    const countrySel = document.getElementById('wifiCountrySelect');
    if (isApplying && countrySel && countrySel.dataset.loaded === '1') {
      data.country = countrySel.value;
    }
    const passError = wifiPassphraseError(data.password, { open: data.open });
    if (passError) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${passError}</span>`;
      return;
    }

    try {
      if (status) {
        status.innerHTML = isApplying
          ? `<span class="subtle">${t('wifi_testing_before_switch')}</span>`
          : `<span class="subtle">${t('saving_wifi')}</span>`;
      }
      const res = await this.client.saveWifi(data);
      if (res && res.ok === false) {
        // the Hub answered: a refusal, not a lost reply
        throw Object.assign(new Error(res.error || t('failed_save_wifi')), { status: 200 });
      }
      if (status) {
        status.innerHTML = isApplying
          ? `<span style="color:var(--success); font-weight:600;">${t('wifi_verified_applied')}</span>`
          : `<span style="color:var(--success); font-weight:600;">${t('wifi_settings_saved')}</span>`;
      }
    } catch (err) {
      if (status) {
        // No reply at all (no HTTP status) while applying: the test moved the Hub to the new
        // network, and from another network or subnet its answer cannot come back. Not a failure.
        status.innerHTML = isApplying && err.status === undefined
          ? `<span style="color:var(--warning); font-weight:600;">${t('wifi_no_answer_new_address')}</span>`
          : `<span style="color:var(--danger); font-weight:600;">${escapeHtml(err.message)}</span>`;
      }
    }
  }

  /* -------------------------------------------------------------
   * 11. Backup & Restore View
   * ------------------------------------------------------------- */
  loadBackupView() { }

  async exportBackupItem(target) {
    try {
      const url = this.client.baseUrl ? `${this.client.baseUrl}/export/${target}` : `/export/${target}`;
      const res = await fetch(url, { headers: this.client.getHeaders() });
      if (!res.ok) {
        if (res.status === 404) {
          showToast(tf('no_saved_data_export', { target: target }), 'info');
          return;
        }
        throw new Error(`HTTP ${res.status}`);
      }
      const blob = await res.blob();
      const a = document.createElement('a');
      const filename = target === 'bundle' ? 'harmony_backup_bundle.json' :
        (target === 'network' || target === 'wifi' || target === 'auth') ?
          `${target}.conf` : `${target}.json`;
      a.href = URL.createObjectURL(blob);
      a.download = filename;
      document.body.appendChild(a);
      a.click();
      setTimeout(() => {
        URL.revokeObjectURL(a.href);
        a.remove();
      }, 1000);
    } catch (err) {
      alert(t("export_failed") + err.message);
    }
  }

  async restoreBackupPayload() {
    const target = document.getElementById('backupTarget')?.value;
    const payload = document.getElementById('backupPayload')?.value.trim();
    const restoreNet = !!document.getElementById('restoreNetworkCheckbox')?.checked;
    const status = document.getElementById('backupImportStatus');
    if (!payload) return alert(t("enter_backup_payload"));
    const confirmMsg = restoreNet ?
      tf('restore_backup_net_confirm', { target: target }) :
      tf('restore_backup_safe_confirm', { target: target });
    if (!await showConfirm(confirmMsg, { title: t('title_restore_backup'), okText: t('btn_restore') })) return;
    try {
      if (status) status.textContent = t('restoring_status');
      const reply = await this.client.restoreBackup(target, payload, restoreNet);
      if (status) status.innerHTML = `<span style="color:var(--success)">${t('restored_status')}</span>`;
      alert(t("backup_restore_complete"));
      await this.refreshData();
      // an import that turned authentication on answers the accounts and tokens to check
      if (reply?.to_check && typeof this.showSwitchCheck === 'function') {
        this.pendingSwitchCheck = reply.to_check;
        await this.showSwitchCheck();
      }
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${t('restore_failed_status')}${escapeHtml(err.message)}</span>`;
    }
  }

  /* -------------------------------------------------------------
   * 12. System Management View
   * ------------------------------------------------------------- */
  async loadSystemView() {
    this.client.getSettings().then(st => {
      if (st) {
        if (st.hub_name) {
          const inp = document.getElementById('hubCustomNameInput');
          if (inp) inp.value = st.hub_name;
          const label = document.getElementById('activeHubLabel');
          if (label) label.textContent = st.hub_name;
        }
        const ntpInp = document.getElementById('hubNtpServerInput');
        if (ntpInp && st.ntp_server) ntpInp.value = st.ntp_server;
        const tzEl = document.getElementById('hubTimezoneSelect') || document.getElementById('hubTimezoneInput');
        if (tzEl && st.timezone) {
          tzEl.value = st.timezone;
          if (!tzEl.value) {
            const norm = st.timezone.split(',')[0].trim();
            for (const opt of tzEl.options) {
              if (opt.value.split(',')[0].trim() === norm ||
                  (st.timezone.includes('/') && opt.textContent.includes(st.timezone.split('/').pop().replace(/_/g, ' ')))) {
                opt.selected = true;
                break;
              }
            }
          }
          if (!tzEl.value && st.timezone) {
            // Custom timezone not in preset list
            const opt = document.createElement('option');
            opt.value = st.timezone;
            opt.textContent = tf('timezone_custom', { tz: st.timezone });
            opt.selected = true;
            tzEl.appendChild(opt);
            tzEl.value = st.timezone;
          }
        }
        // a Hub without update_repo_default (v3) has the v4 branch: '' resets one kept from another Hub
        setOtaSource(st.update_repo, st.update_repo_default || '');
        const repoInp = document.getElementById('updateRepo');
        if (repoInp) repoInp.value = otaSource();
        const mdnsCb = document.getElementById('hubMdnsEnabled');
        if (mdnsCb && st.mdns_enabled !== undefined) mdnsCb.checked = Boolean(st.mdns_enabled);
        const legacyCb = document.getElementById('hubLegacyEnabled');
        if (legacyCb && st.legacy_enabled !== undefined) legacyCb.checked = Boolean(st.legacy_enabled);
        const ledSel = document.getElementById('hubLedModeSelect');
        if (ledSel) {
          /* Older settings use values the Hub still accepts; this is how the Hub
             shows each. The Hub shows any other value as green, so the select does too. */
          const legacy = {
            always_on: 'green', always_off: 'off', orange: 'amber',
            flashing_slow: 'green', flashing_fast: 'green'
          };
          const raw = String(st.led_mode || 'green').toLowerCase();
          const mode = legacy[raw] || raw;
          ledSel.value = ['green', 'amber', 'red', 'off'].includes(mode) ? mode : 'green';
        }
      }
    }).catch(() => { });

    await Promise.allSettled([
      this.refreshServiceStatuses(),
      this.refreshSystemInfo(),
      this.refreshLogs(),
      this.loadUserAccounts(),
      this.loadOidcSettings(),
      this.loadPersonalAccessTokens(),
      this.refreshUsbStorage()
    ]);
    this.updateIconCacheUI();
  }

  /* A button in an action row; after its action the row is refreshed */
  kpkgButton(actions, label, run, refresh) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn btn-sm btn-secondary';
    btn.textContent = label;
    btn.addEventListener('click', async () => {
      btn.disabled = true;
      try {
        await run();
      } catch (err) {
        showToast(tf('error_msg', { error: err.message }), 'error');
      }
      refresh();
    });
    actions.appendChild(btn);
  }

  /* Removes a package and waits for the end: the Hub refuses one whose driver is loaded */
  async removeKernelPackage(name) {
    await this.client.kernelPackageAction('remove', name);
    let st;
    for (let i = 0; i < 30; i++) {
      st = await this.client.getKernelPackages();
      if (!st.busy) break;
      await new Promise((r) => setTimeout(r, 1000));
    }
    if (st.failed) throw new Error(st.message || 'kpkg-remove');
  }

  /* The USB Wi-Fi adapter's drivers: the usb-wifi kernel module package (GET /api/kernel-packages).
   * The Hub installs it by itself (switch turned on, adapter found at boot); shown while it does,
   * when it failed (retry), when the update source holds a newer system (update installs it) and
   * when a restart takes the adapter; with the switch off, installed ones can be removed. Nothing
   * for a Hub without packages. */
  async refreshUsbWifiPackage() {
    const box = document.getElementById('usbWifiPackage');
    const state = document.getElementById('usbWifiPackageState');
    const actions = document.getElementById('usbWifiPackageActions');
    if (!box || !state || !actions) return;
    clearTimeout(this._usbWifiPkgPoll);
    let st;
    try {
      st = await this.client.getKernelPackages();
    } catch {
      box.style.display = 'none';   // an older Hub: no packages
      return;
    }
    const pkg = (st.packages || []).find((p) => p.name === 'usb-wifi');
    const adapterOn = document.getElementById('usbWifiAdapterToggle')?.checked;
    actions.innerHTML = '';
    const removable = pkg && pkg.installed && pkg.used === false;
    if (!pkg || (!adapterOn && !pkg.needed && !st.busy && !removable)) {
      box.style.display = 'none';
      return;
    }
    box.style.display = '';
    const refresh = () => this.refreshUsbWifiPackage();
    if (st.busy) {
      state.textContent = t('kpkg_wifi_installing');
      this._usbWifiPkgPoll = setTimeout(refresh, 3000);
    } else if (pkg.installed) {
      state.textContent = pkg.restart_needed ? t('kpkg_wifi_restart') : t('kpkg_wifi_installed');
      if (removable) this.kpkgButton(actions, t('kpkg_remove_btn'), () => this.removeKernelPackage('usb-wifi'), refresh);
    } else if (st.update_required) {
      state.textContent = t('kpkg_update_required');
      this.kpkgButton(actions, t('kpkg_update_btn'), () => this.installSoftwareUpdate(), refresh);
    } else {
      state.textContent = pkg.needed ? tf('kpkg_wifi_needed', { driver: pkg.driver || '' }) : t('kpkg_wifi_missing');
      if (st.failed && st.message) state.textContent += ' ' + tf('usb_storage_failed', { message: st.message });
      this.kpkgButton(actions, t('kpkg_install_btn'), () => this.client.kernelPackageAction('install', 'usb-wifi'), refresh);
    }
  }

  /* Data and cache on a USB stick (GET /api/usb-storage); actions run on the Hub in the background */
  async refreshUsbStorage() {
    const status = document.getElementById('usbStorageStatus');
    const actions = document.getElementById('usbStorageActions');
    if (!status || !actions) return;
    let st;
    try {
      st = await this.client.getUsbStorage();
    } catch (err) {
      status.textContent = tf('error_msg', { error: err.message });
      return;
    }
    actions.innerHTML = '';
    clearTimeout(this._usbStoragePoll);
    if (st.busy) {
      status.textContent = t('usb_storage_busy');
      this._usbStoragePoll = setTimeout(() => this.refreshUsbStorage(), 2000);
      return;
    }
    const mb = (kb) => Math.round((kb || 0) / 1024);
    const button = (label, run) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'btn btn-sm btn-secondary';
      btn.textContent = label;
      btn.addEventListener('click', async () => {
        btn.disabled = true;
        try {
          await run();
        } catch (err) {
          showToast(tf('error_msg', { error: err.message }), 'error');
        }
        this.refreshUsbStorage();
      });
      actions.appendChild(btn);
    };
    const disable = async () => {
      if (await showConfirm(t('usb_storage_disable_confirm'), { title: t('usb_storage_title') })) {
        await this.client.usbStorageAction('disable');
      }
    };
    let text;
    if (st.mode === 'usb') {
      text = tf('usb_storage_mode_usb', { device: st.device, free: mb(st.free_kb), total: mb(st.total_kb) });
      button(t('usb_storage_disable_btn'), disable);
    } else if (st.mode === 'usb-missing') {
      text = t('usb_storage_mode_missing');
      button(t('usb_storage_disable_btn'), disable);
    } else {
      text = t('usb_storage_mode_flash');
      for (const d of st.disks || []) {
        const vars = { device: d.device, size: mb(d.size_kb) };
        button(tf('usb_storage_setup_btn', vars), async () => {
          if (await showConfirm(tf('usb_storage_setup_confirm', vars), { title: t('usb_storage_title') })) {
            await this.client.usbStorageAction('setup', { device: d.device, confirm: true });
          }
        });
      }
      if (!(st.disks || []).length) text += ' ' + t('usb_storage_scan_note');
      button(t('usb_storage_scan_btn'), () => this.client.usbStorageAction('scan'));
    }
    // its drivers: the usb-storage package, which scan and setup install first
    if (st.mode === 'flash' && st.package === 'missing') text += ' ' + t('kpkg_storage_missing');
    if (st.mode === 'flash' && st.package === 'installed' && !(st.disks || []).length) {
      this.kpkgButton(actions, t('kpkg_remove_btn'), () => this.removeKernelPackage('usb-storage'), () => this.refreshUsbStorage());
    }
    if (st.update_required) {
      text += ' ' + t('kpkg_update_required');
      this.kpkgButton(actions, t('kpkg_update_btn'), () => this.installSoftwareUpdate(), () => this.refreshUsbStorage());
    } else if (st.failed && st.message) {
      text += ' ' + tf('usb_storage_failed', { message: st.message });
    }
    status.textContent = text;
  }

  updateIconCacheUI() {
    if (!this.isNative) return;
    const badge = document.getElementById('iconCacheStatusBadge');
    const detail = document.getElementById('iconCacheDetail');
    if (!badge) return;

    const count = getCachedIconsCount();
    if (count > 0) {
      badge.className = 'badge badge-success';
      badge.style.background = 'rgba(16, 185, 129, 0.15)';
      badge.style.color = '#10b981';
      badge.textContent = tf('icons_cached_count', { count: count });
      if (detail) detail.textContent = t('icons_offline_ready');
    } else if (stockIconsAvailable) {
      badge.className = 'badge';
      badge.style.background = 'rgba(59, 130, 246, 0.15)';
      badge.style.color = 'var(--accent)';
      badge.textContent = t('icons_streaming_hub');
      if (detail) detail.textContent = t('icons_streaming_hint');
    } else {
      badge.className = 'badge';
      badge.style.background = 'rgba(239, 68, 68, 0.15)';
      badge.style.color = '#ef4444';
      badge.textContent = t('icons_none_cached');
      if (detail) detail.textContent = t('icons_sync_hint');
    }
  }

  async syncIconPack(source = 'hub') {
    const progressWrap = document.getElementById('iconSyncProgressWrap');
    const statusText = document.getElementById('iconSyncStatusText');
    const progressBar = document.getElementById('iconSyncProgressBar');
    const pctLabel = document.getElementById('iconSyncPct');

    if (progressWrap) progressWrap.style.display = 'block';
    if (statusText) statusText.textContent = t(source === 'hub' ? 'icons_sync_starting_hub' : 'icons_sync_starting_ota');
    if (progressBar) progressBar.style.width = '0%';
    if (pctLabel) pctLabel.textContent = '0%';

    const onProgress = (p) => {
      const pct = p.percent || 0;
      if (progressBar) progressBar.style.width = `${pct}%`;
      if (pctLabel) pctLabel.textContent = `${pct}%`;
      if (statusText) {
        if (p.message) statusText.textContent = p.message;
        else if (p.filename) statusText.textContent = tf('icons_caching_file', { file: p.filename, current: p.current, total: p.total });
      }
    };

    try {
      let res;
      if (source === 'hub') {
        res = await syncIconsFromHub(this.client.baseUrl, this.client, onProgress);
      } else {
        res = await syncIconsFromOta(onProgress);
      }
      setStockIconsAvailable(true);
      if (progressBar) progressBar.style.width = '100%';
      if (pctLabel) pctLabel.textContent = '100%';
      if (statusText) statusText.textContent = tf('icons_sync_completed', { count: res.count });
      showToast(tf('cached_icons_offline', { count: res.count }), 'success');
      this.updateIconCacheUI();
      await this.loadAvailableIcons(true);
      if (this.currentTab === 'activity-remote') this.renderActivityRemote();
      else if (this.currentTab === 'control') this.renderControlView();
      setTimeout(() => {
        if (progressWrap) progressWrap.style.display = 'none';
      }, 4000);
    } catch (err) {
      console.error('Icon sync error:', err);
      if (statusText) statusText.textContent = tf('failed_msg', { error: err.message });
      showToast(t("icon_sync_failed") + err.message, 'error');
      setTimeout(() => {
        if (progressWrap) progressWrap.style.display = 'none';
      }, 6000);
    }
  }

  async clearLocalIconCache() {
    const ok = await showConfirm(t('clear_icon_cache_confirm'), {
      title: t('clear_icon_cache', 'Clear Icon Cache'),
      icon: '🗑️'
    });
    if (!ok) return;
    await clearIconCache();
    failedIconUrls.clear();
    this.updateIconCacheUI();
    showToast(t("icon_cache_cleared"), 'info');
  }

  async refreshServiceStatuses() {
    const rfBadge = document.getElementById('svcRfBadge');
    const btBadge = document.getElementById('svcBtBadge');
    const rfBtn = document.getElementById('btnToggleRfSvc');
    const btBtn = document.getElementById('btnToggleBtSvc');

    try {
      const svcs = await this.client.getServices();
      this.servicesState = svcs;

      if (rfBadge && rfBtn) {
        if (svcs.rf_enabled) {
          rfBadge.className = svcs.rf_running ? 'badge badge-success' : 'badge badge-warning';
          rfBadge.textContent = svcs.rf_running ? t('service_running') : t('service_enabled_idle');
          rfBtn.textContent = t('disable_rf_btn');
          rfBtn.className = 'btn btn-sm btn-danger';
        } else {
          rfBadge.className = 'badge badge-danger';
          rfBadge.textContent = t('disabled');
          rfBtn.textContent = t('enable_rf_btn');
          rfBtn.className = 'btn btn-sm btn-primary';
        }
      }

      if (btBadge && btBtn) {
        if (svcs.bt_enabled) {
          btBadge.className = svcs.bt_running ? 'badge badge-success' : 'badge badge-warning';
          btBadge.textContent = svcs.bt_running ? t('service_running') : t('service_enabled_idle');
          btBtn.textContent = t('disable_bluetooth_btn');
          btBtn.className = 'btn btn-sm btn-danger';
        } else {
          btBadge.className = 'badge badge-danger';
          btBadge.textContent = t('disabled');
          btBtn.textContent = t('enable_bluetooth_btn');
          btBtn.className = 'btn btn-sm btn-primary';
        }
      }
    } catch (err) {
      if (rfBadge) { rfBadge.className = 'badge badge-danger'; rfBadge.textContent = t('offline'); }
      if (btBadge) { btBadge.className = 'badge badge-danger'; btBadge.textContent = t('offline'); }
    }
  }

  async toggleRfService() {
    const isEnabled = this.servicesState ? this.servicesState.rf_enabled : false;
    const action = isEnabled ? 'disable' : 'enable';
    if (!await showConfirm(action === 'disable' ? t('disable_rf_service_confirm') : t('enable_rf_service_confirm'), { title: action === 'disable' ? t('disable_rf_service_btn', 'Disable RF Service') : t('enable_rf_service_btn', 'Enable RF Service'), okText: action === 'disable' ? t('disable', 'Disable') : t('enable', 'Enable') })) return;

    try {
      await this.client.toggleRfService(!isEnabled);
      await this.refreshServiceStatuses();
    } catch (err) {
      alert(t('failed_toggle_rf', 'Failed to toggle RF: ') + err.message);
    }
  }

  async toggleBtService() {
    const isEnabled = this.servicesState ? this.servicesState.bt_enabled : false;
    const action = isEnabled ? 'disable' : 'enable';
    if (!await showConfirm(action === 'disable' ? t('disable_bt_service_confirm') : t('enable_bt_service_confirm'), { title: action === 'disable' ? t('disable_bt_service', 'Disable Bluetooth Service') : t('enable_bt_service', 'Enable Bluetooth Service'), okText: action === 'disable' ? t('disable', 'Disable') : t('enable', 'Enable') })) return;

    try {
      await this.client.toggleBtService(!isEnabled);
      await this.refreshServiceStatuses();
    } catch (err) {
      alert(t('failed_toggle_bt', 'Failed to toggle Bluetooth: ') + err.message);
    }
  }

  async refreshLogs() {
    const logsEl = document.getElementById('sysLogsPre');
    const source = document.getElementById('sysLogSource')?.value || 'daemon';
    try {
      const res = await this.client.getLogs(source);
      if (logsEl) {
        logsEl.textContent = (res && (res.log || res.logs)) ? (res.log || res.logs) : (typeof res === 'string' ? res : t('no_log_entries'));
        logsEl.scrollTop = logsEl.scrollHeight;
      }
    } catch (err) {
      if (logsEl) logsEl.textContent = tf('failed_load_logs', { error: err.message });
    }
  }

  async refreshSystemInfo() {
    const infoEl = document.getElementById('sysInfoPre');
    const netEl = document.getElementById('sysNetInfoPre');

    try {
      const sys = await this.client.getSystemInfo();
      if (sys && sys.ok) {
        const btnReset = document.getElementById('btnFactoryResetHub');
        const m = /Linux version (\d+)\./.exec(sys.kernel || '');
        if (btnReset && m && +m[1] >= 5) {
          btnReset.style.display = 'none';
        }
        if (infoEl) {
          const mem = kb => (kb != null && !isNaN(kb) ? `${Math.round(kb / 1024)} MB (${kb} kB)` : 'N/A');
          const rows = [
            [t('sysinfo_kernel'), sys.kernel || 'Linux'],
            [t('firmware'), sys.firmware || t('unknown')],
            [t('uptime'), sys.uptime || t('unknown')],
            [t('sysinfo_load_average'), sys.loadavg || 'N/A'],
            [t('sysinfo_memory_total'), mem(sys.mem_total_kb)],
            [t('sysinfo_memory_free'), mem(sys.mem_free_kb)],
            [t('sysinfo_memory_avail'), mem(sys.mem_available_kb)],
          ];
          const zramAvail = Boolean(sys.zram_available || (sys.swap_total_kb > 0));
          if (zramAvail) {
            const swapTotal = sys.swap_total_kb || 0;
            const swapFree = sys.swap_free_kb ?? swapTotal;
            const swapUsed = sys.swap_used_kb != null ? sys.swap_used_kb : Math.max(0, swapTotal - swapFree);
            const usedMb = Math.round(swapUsed / 1024);
            const totalMb = Math.round(swapTotal / 1024);
            const pct = swapTotal > 0 ? Math.round((swapUsed * 100) / swapTotal) : 0;
            rows.push([t('sysinfo_zram'), t('available', 'Available')]);
            if (swapTotal > 0) {
              rows.push([t('sysinfo_zram_usage'), `${usedMb} MB / ${totalMb} MB (${pct}%)`]);
            }
          } else {
            rows.push([t('sysinfo_zram'), t('not_available', 'Not available')]);
          }
          // values in one column after the longest label of the chosen language
          const width = Math.max(...rows.map(([label]) => label.length)) + 2;
          const text = rows.map(([label, value]) => `${(label + ':').padEnd(width)}${value}\n`).join('');
          infoEl.textContent = text;
        }
        if (netEl && sys.network_details) {
          netEl.textContent = sys.network_details;
        }
        if (typeof sys.log_level !== 'undefined') {
          const sel = document.getElementById('sysLogLevelSelect');
          if (sel) sel.value = String(sys.log_level);
          // Save stays off until the Hub's level is shown: a save before would write Default
          const saveBtn = document.getElementById('btnSaveDebug');
          if (saveBtn) saveBtn.disabled = false;
        }
      }
    } catch (err) {
      if (infoEl) infoEl.textContent = tf('failed_load_sysinfo', { error: err.message });
    }
  }

  async saveDebugLogging() {
    const status = document.getElementById('sysDebugStatus');
    const sel = document.getElementById('sysLogLevelSelect');
    const lvl = sel ? parseInt(sel.value, 10) : 1;
    try {
      await this.client.saveSystemAction('log_level', { logLevel: lvl });
      if (status) status.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  applyRoleRestrictions() {
    const isUser = (this.userRole === 'user');

    // Settings nav button and drawer items
    document.querySelectorAll('.nav-tab-btn[data-tab="overview"], .drawer-item[data-view-target="overview"], .drawer-item[data-view-target="network"], .drawer-item[data-view-target="mqtt"], .drawer-item[data-view-target="backup"], .drawer-item[data-view-target="system"], .drawer-item[data-view-target="firmware"], .drawer-item[data-view-target="ir"], .drawer-item[data-view-target="bluetooth"], .drawer-item[data-view-target="remotes"]').forEach(el => {
      el.style.display = isUser ? 'none' : '';
    });

    // Activities editor & icon buttons
    document.querySelectorAll('#actNewBtn, .btn-act-edit, .btn-act-icon').forEach(el => {
      el.style.display = isUser ? 'none' : '';
    });

    // Role badge display in header if auth enabled
    const userBadge = document.getElementById('headerUserBadge');
    if (this.authEnabled && this.currentUser) {
      if (!userBadge) {
        const wrap = document.getElementById('hubStatusPill') || document.querySelector('.header-right');
        if (wrap) {
          const b = document.createElement('span');
          b.id = 'headerUserBadge';
          b.className = 'badge';
          b.style.fontSize = '10px';
          b.style.marginLeft = '6px';
          b.style.background = isUser ? 'rgba(59, 130, 246, 0.15)' : 'rgba(16, 185, 129, 0.15)';
          b.style.color = isUser ? 'var(--accent)' : '#10b981';
          b.textContent = `${this.currentUser} (${isUser ? t('role_user') : t('role_admin')})`;
          wrap.appendChild(b);
        }
      } else {
        userBadge.style.display = '';
        userBadge.style.background = isUser ? 'rgba(59, 130, 246, 0.15)' : 'rgba(16, 185, 129, 0.15)';
        userBadge.style.color = isUser ? 'var(--accent)' : '#10b981';
        userBadge.textContent = `${this.currentUser} (${isUser ? t('role_user') : t('role_admin')})`;
      }
    } else if (userBadge) {
      userBadge.style.display = 'none';
    }

    // Force redirection if non-admin is viewing a settings panel
    const allowed = ['activities', 'control', 'activity-remote', 'hubs'];
    if (isUser && !allowed.includes(this.currentTab)) {
      this.switchTab('activities', false);
    }
  }

}
