import { HarmonyClient } from '../api.js';
import { getSavedHubs, saveHub, deleteHub, getActiveHub, setActiveHubId } from '../storage.js';
import { RemoteEngine } from '../remote-engine.js';
import { bindBtPagesToProfile, readBtPages } from './bt_pages_ui.js';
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
import { pluginInputValue, pluginDefaultCommands, pluginPresetRequest } from './plugin_fields.js';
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
import { deviceDelayError } from './form_limits.js';
import { readInputRows, checkInputRows, inputsPayload, renderInputRows, inputsTableToSend } from './device_inputs.js';
import { HarmonyAppIconPicker } from './app_icons_picker.js';
import { showAlert } from './app_icons_ui.js';
import { deviceUsersOf, deviceUsersText } from './decision_dialogs.js';
import { createBtPinDialog } from './bt_pin_dialog.js';

export class HarmonyAppEventsNav extends HarmonyAppIconPicker {
  bindNavigationAndDeviceEvents() {
    // Language Switchers
    const onLangChange = (e) => {
      setLanguage(e.target.value);
    };
    document.getElementById('langSelect')?.addEventListener('change', onLangChange);
    document.getElementById('drawerLangSelect')?.addEventListener('change', onLangChange);

    // Drawer Navigation
    const btnOpenDrawer = document.getElementById('btnOpenDrawer');
    const btnCloseDrawer = document.getElementById('btnCloseDrawer');
    const drawerBackdrop = document.getElementById('drawerBackdrop');
    const appDrawer = document.getElementById('appDrawer');

    const toggleDrawer = (open) => {
      if (appDrawer) appDrawer.classList.toggle('active', open);
      if (drawerBackdrop) drawerBackdrop.classList.toggle('active', open);
    };

    if (btnOpenDrawer) btnOpenDrawer.addEventListener('click', () => toggleDrawer(true));
    if (btnCloseDrawer) btnCloseDrawer.addEventListener('click', () => toggleDrawer(false));
    if (drawerBackdrop) drawerBackdrop.addEventListener('click', () => toggleDrawer(false));

    // Offline Banner Retry Button
    document.getElementById('btnRetryConn')?.addEventListener('click', () => this.recheckConnection(true));

    // Dry-run Banner Disable Button
    document.getElementById('btnDisableDryRun')?.addEventListener('click', async () => {
      const btn = document.getElementById('btnDisableDryRun');
      if (btn) btn.disabled = true;
      try {
        await this.client.saveSettings({ dry_run: 0 });
        const banner = document.getElementById('hubDryRunBanner');
        if (banner) banner.style.display = 'none';
        showToast(t('dry_run_disabled', 'Dry-Run disabled. Physical hardware commands active.'), 'success');
      } catch (err) {
        showToast(tf('dry_run_disable_failed', { error: err.message }), 'error');
      } finally {
        if (btn) btn.disabled = false;
      }
    });

    // Visibility / App Resume listener (Android WebView & browser background recovery)
    document.addEventListener('visibilitychange', () => {
      if (document.visibilityState === 'visible' && this.activeHub) {
        if (!this.isHubOnline || !this.client.isWsConnected()) {
          this.recheckConnection(false);
        }
      }
    });

    // Top Navigation Tabs
    document.querySelectorAll('.nav-tab-btn').forEach(btn => {
      btn.addEventListener('click', () => {
        const tab = btn.getAttribute('data-tab');
        if (tab) this.switchTab(tab);
      });
    });

    // Bottom Navigation Items
    document.querySelectorAll('.app-nav .nav-item').forEach(btn => {
      btn.addEventListener('click', () => {
        if (btn.id === 'navItemMore') {
          toggleDrawer(true);
          return;
        }
        const tab = btn.getAttribute('data-tab');
        if (tab) this.switchTab(tab);
      });
    });

    // Drawer Menu Items
    document.querySelectorAll('.drawer-item').forEach(btn => {
      btn.addEventListener('click', () => {
        const target = btn.getAttribute('data-view-target');
        if (target) {
          this.switchTab(target);
          toggleDrawer(false);
        }
      });
    });

    // Settings Navigation Cards & data-view-target shortcuts
    document.querySelectorAll('[data-view-target], .settings-nav-card').forEach(btn => {
      btn.addEventListener('click', (e) => {
        if (e.target.tagName === 'BUTTON' && !btn.classList.contains('btn') && !btn.classList.contains('nav-tab-btn')) return;
        const target = btn.getAttribute('data-view-target');
        if (target) {
          this.switchTab(target);
          toggleDrawer(false);
        }
      });
    });

    // Back to Settings button in sub-views
    document.querySelectorAll('.btn-back-settings').forEach(btn => {
      btn.addEventListener('click', () => this.switchTab('overview'));
    });

    // Segmented Control Navigations (Mobile UX optimization)
    // 1. Activity Editor Tabs
    const actNav = document.getElementById('actEditTabsNav');
    if (actNav) {
      actNav.querySelectorAll('.segmented-btn').forEach(btn => {
        btn.addEventListener('click', () => {
          const tab = btn.getAttribute('data-act-tab');
          actNav.querySelectorAll('.segmented-btn').forEach(b => b.classList.toggle('active', b === btn));
          const pProfile = document.getElementById('actTabPanelProfile');
          const pStart = document.getElementById('actTabPanelStart');
          const pStop = document.getElementById('actTabPanelStop');
          if (pProfile) pProfile.style.display = (tab === 'profile') ? 'block' : 'none';
          if (pStart) pStart.style.display = (tab === 'start') ? 'block' : 'none';
          if (pStop) pStop.style.display = (tab === 'stop') ? 'block' : 'none';
        });
      });
    }

    // 2. IR Studio Mobile Tabs
    const irNav = document.getElementById('irStudioMobileNav');
    if (irNav) {
      irNav.querySelectorAll('.segmented-btn').forEach(btn => {
        btn.addEventListener('click', () => {
          const tab = btn.getAttribute('data-ir-tab');
          irNav.querySelectorAll('.segmented-btn').forEach(b => b.classList.toggle('active', b === btn));
          const colLeft = document.getElementById('irStudioColLeft');
          const colRight = document.getElementById('irStudioColRight');
          const devProp = document.getElementById('devicePropertiesBox');
          const cmdsWrap = document.getElementById('curDevCmdsWrap');
          if (window.innerWidth <= 768) {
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
        });
      });
    }

    // 3. Harmony Remote Button Mapping Modal Listeners
    document.getElementById('remoteCancelBtn')?.addEventListener('click', () => {
      const m = document.getElementById('remoteBtnModal');
      if (m) m.style.display = 'none';
    });
    document.getElementById('remoteModalCloseBtn')?.addEventListener('click', () => {
      const m = document.getElementById('remoteBtnModal');
      if (m) m.style.display = 'none';
    });
    document.getElementById('remoteBtnModal')?.addEventListener('click', (e) => {
      if (e.target.id === 'remoteBtnModal') e.target.style.display = 'none';
    });
    document.getElementById('remoteScreenFrame')?.addEventListener('click', () => {
      const sec = document.getElementById('remoteSectionScreen');
      if (sec) sec.scrollIntoView({ behavior: 'smooth' });
    });

    // 4. BT Remote B25 Button Mapping Modal Listeners
    document.getElementById('b25CancelBtn')?.addEventListener('click', () => {
      const m = document.getElementById('b25BtnModal');
      if (m) m.style.display = 'none';
    });
    document.getElementById('b25ModalCloseBtn')?.addEventListener('click', () => {
      const m = document.getElementById('b25BtnModal');
      if (m) m.style.display = 'none';
    });
    document.getElementById('b25BtnModal')?.addEventListener('click', (e) => {
      if (e.target.id === 'b25BtnModal') e.target.style.display = 'none';
    });

    // Responsive window resize listener to restore desktop multi-column visibility
    window.addEventListener('resize', () => {
      if (window.innerWidth > 768) {
        ['irStudioColLeft', 'irStudioColRight', 'devicePropertiesBox', 'curDevCmdsWrap',
          'remoteColVisual', 'remoteColConfig', 'remoteSectionScreen', 'remoteSectionPresets',
          'b25ColVisual', 'b25ColPresets'].forEach(id => {
            const el = document.getElementById(id);
            if (el) el.style.display = '';
          });
      }
    });

    // Hub Switcher Button & Pill in Header (Native Android App Only)
    if (this.isNative) {
      const hubBtn = document.getElementById('hubSelectorBtn');
      if (hubBtn) {
        hubBtn.addEventListener('click', () => this.switchTab('hubs'));
      }
      const hubPill = document.getElementById('hubStatusPill') || document.querySelector('.hub-status-pill');
      if (hubPill) {
        hubPill.addEventListener('click', () => this.switchTab('hubs'));
      }
      const hubLabel = document.getElementById('activeHubLabel');
      if (hubLabel) {
        hubLabel.addEventListener('click', () => this.switchTab('hubs'));
      }
    }

    // Power Off in Banner
    const pwrBtn = document.getElementById('btnBannerPowerOff');
    if (pwrBtn) {
      pwrBtn.addEventListener('click', async () => {
        if (await showConfirm(t('power_off_act_confirm'), { title: t('power_off_act', 'Power Off Activity'), okText: t('power_off', 'Power Off') })) {
          await this.stopActivity();
        }
      });
    }

    // Add Hub Button in Hubs View
    const addHubBtn = document.getElementById('btnAddHub');
    if (addHubBtn) {
      addHubBtn.addEventListener('click', () => this.openAddHubModal());
    }

    // Stepper navigation in IR Setup
    document.querySelectorAll('.step-btn').forEach(btn => {
      btn.addEventListener('click', () => {
        const target = btn.getAttribute('data-step-target');
        document.querySelectorAll('.step-btn').forEach(b => {
          b.classList.toggle('btn-primary', b === btn);
          b.classList.toggle('btn-ghost', b !== btn);
        });
        document.querySelectorAll('.wizard-panel').forEach(p => {
          p.style.display = p.getAttribute('data-panel') === target ? 'block' : 'none';
        });
        if (target === 'manage') this.populateManageDevices();
        if (target === 'verify') this.populateVerifyDropdowns();
      });
    });

    // Activities Actions
    document.getElementById('actRefreshBtn')?.addEventListener('click', () => this.loadActivitiesView());
    document.getElementById('actNewBtn')?.addEventListener('click', () => this.openActivityEditor(null));
    document.getElementById('actEditorCloseBtn')?.addEventListener('click', () => {
      const box = document.getElementById('actEditorBox');
      if (box) box.style.display = 'none';
    });
    document.getElementById('actCancelBtn')?.addEventListener('click', () => {
      const box = document.getElementById('actEditorBox');
      if (box) box.style.display = 'none';
    });
    document.getElementById('actSaveBtn')?.addEventListener('click', () => this.saveCurrentActivity());
    document.getElementById('actDeleteBtn')?.addEventListener('click', () => this.deleteCurrentActivity());

    document.getElementById('actAddStartCmdBtn')?.addEventListener('click', () => this.addSequenceStep('actStartStepsList', 'Command'));
    document.getElementById('actAddStartDelayBtn')?.addEventListener('click', () => this.addSequenceStep('actStartStepsList', 'Delay'));
    document.getElementById('actAddStartSwitchedBtn')?.addEventListener('click', () => this.addSequenceStep('actStartStepsList', 'Switched'));
    document.getElementById('actAddStopCmdBtn')?.addEventListener('click', () => this.addSequenceStep('actStopStepsList', 'Command'));
    document.getElementById('actAddStopDelayBtn')?.addEventListener('click', () => this.addSequenceStep('actStopStepsList', 'Delay'));
    document.getElementById('actAddStopSwitchedBtn')?.addEventListener('click', () => this.addSequenceStep('actStopStepsList', 'Switched'));

    document.getElementById('actTestStartSeqBtn')?.addEventListener('click', () => this.testLiveSequence('actStartStepsList'));
    document.getElementById('actTestStopSeqBtn')?.addEventListener('click', () => this.testLiveSequence('actStopStepsList'));
    document.getElementById('previewSimulateBtn')?.addEventListener('click', () => this.simulateActivityTransition());
    document.getElementById('previewCloseBtn')?.addEventListener('click', () => {
      const box = document.getElementById('previewResultsBox');
      if (box) box.style.display = 'none';
    });

    // IR Studio Actions
    document.getElementById('btnStudioAddDevice')?.addEventListener('click', () => {
      const box = document.getElementById('studioNewDeviceBox');
      if (box) {
        const isOpening = (box.style.display === 'none');
        box.style.display = isOpening ? 'block' : 'none';
        if (isOpening && typeof this.updateDeviceStudioPluginTypes === 'function') {
          this.updateDeviceStudioPluginTypes();
        }
      }
    });
    document.getElementById('btnStudioCancelNewDevice')?.addEventListener('click', () => {
      const box = document.getElementById('studioNewDeviceBox');
      if (box) box.style.display = 'none';
    });
    document.querySelectorAll('.ir-add-tab').forEach(tab => {
      tab.addEventListener('click', () => {
        const mode = tab.getAttribute('data-add-mode');
        document.querySelectorAll('.ir-add-tab').forEach(t => {
          t.classList.toggle('btn-primary', t === tab);
          t.classList.toggle('btn-ghost', t !== tab);
        });
        const pLearn = document.getElementById('addModeLearn');
        const pDb = document.getElementById('addModeDb');
        const pPaste = document.getElementById('addModePaste');
        if (pLearn) pLearn.style.display = (mode === 'learn') ? 'block' : 'none';
        if (pDb) pDb.style.display = (mode === 'database') ? 'block' : 'none';
        if (pPaste) pPaste.style.display = (mode === 'paste') ? 'block' : 'none';
      });
    });
    document.querySelectorAll('.bt-add-tab').forEach(tab => {
      tab.addEventListener('click', () => {
        const mode = tab.getAttribute('data-bt-mode');
        document.querySelectorAll('.bt-add-tab').forEach(t => {
          t.classList.toggle('btn-primary', t === tab);
          t.classList.toggle('btn-ghost', t !== tab);
        });
        const pPresets = document.getElementById('addModeBtPresets');
        const pCustom = document.getElementById('addModeBtCustom');
        if (pPresets) pPresets.style.display = (mode === 'presets') ? 'block' : 'none';
        if (pCustom) pCustom.style.display = (mode === 'custom') ? 'block' : 'none';
      });
    });
    document.querySelectorAll('.plug-add-tab').forEach(tab => {
      tab.addEventListener('click', () => {
        const mode = tab.getAttribute('data-plug-mode');
        document.querySelectorAll('.plug-add-tab').forEach(t => {
          t.classList.toggle('btn-primary', t === tab);
          t.classList.toggle('btn-ghost', t !== tab);
        });
        const pPresets = document.getElementById('addModePluginPresets');
        const pCustom = document.getElementById('addModePluginCustom');
        if (pPresets) pPresets.style.display = (mode === 'presets') ? 'block' : 'none';
        if (pCustom) pCustom.style.display = (mode === 'custom') ? 'block' : 'none';
      });
    });
    document.getElementById('plugPresetsFilter')?.addEventListener('input', () => this.filterPluginPresets());
    document.getElementById('btnPlugAddAllPresets')?.addEventListener('click', () => this.addPluginDefaultPresets());
    document.getElementById('btnTestPlugCustom')?.addEventListener('click', async () => {
      const devId = this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
      const name = document.getElementById('plugCustomCmdName')?.value.trim();
      const code = document.getElementById('plugCustomCmdCode')?.value.trim();
      if (!code) return alert(t('plg_enter_keycode'));
      const stat = document.getElementById('plugCustomStatus');
      if (stat) stat.textContent = t('plg_sending_test');
      try {
        await this.client.sendCommand(devId, name || code);
        if (stat) stat.innerHTML = '<span style="color:var(--success)">' + t('plg_test_sent') + '</span>';
      } catch (err) {
        if (stat) stat.innerHTML = '<span style="color:var(--danger)">' + tfHtml('plg_error_msg', { error: err.message }) + '</span>';
      }
    });
    document.getElementById('btnSavePlugCustom')?.addEventListener('click', async () => {
      const devId = this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
      const name = document.getElementById('plugCustomCmdName')?.value.trim();
      const code = document.getElementById('plugCustomCmdCode')?.value.trim();
      if (!name || !code) return alert(t('plg_enter_name_keycode'));
      const stat = document.getElementById('plugCustomStatus');
      if (stat) stat.textContent = t('plg_saving_cmd');
      try {
        // PLUGIN:<plugin id>:<code>: without the id the Hub sent the command name instead
        const devObj = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
        const plugId = devObj?.plugin || (devObj?.type?.startsWith('plugin:') ? devObj.type.substring(7) : '');
        await this.client.saveLearnedCommand({
          deviceId: devId,
          name,
          raw: code.startsWith('PLUGIN:') ? code : `PLUGIN:${plugId}:${code}`,
          mode: 'plugin'
        });
        if (stat) stat.innerHTML = '<span style="color:var(--success)">' + t('plg_cmd_saved') + '</span>';
        document.getElementById('plugCustomCmdName').value = '';
        document.getElementById('plugCustomCmdCode').value = '';
        await this.refreshData();
        const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
        if (dev) this.updateStudioDeviceView(dev);
      } catch (err) {
        if (stat) stat.innerHTML = '<span style="color:var(--danger)">' + tfHtml('plg_error_msg', { error: err.message }) + '</span>';
      }
    });
    document.getElementById('btPresetsFilter')?.addEventListener('input', () => {
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(document.getElementById('manageDeviceSelect')?.value));
      if (dev) this.renderBtPresetsList(dev);
    });
    document.getElementById('manageDeviceSelect')?.addEventListener('change', (e) => {
      this.selectedIrDeviceId = e.target.value;
      this.updateStudioDeviceView();
    });
    document.getElementById('curDevCmdFilter')?.addEventListener('input', () => {
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(document.getElementById('manageDeviceSelect')?.value));
      if (dev) this.renderStudioCommandsList(dev);
    });
    document.getElementById('btnEditCurrentDevice')?.addEventListener('click', () => {
      const box = document.getElementById('devEditConfigBox');
      if (!box) return;
      const isVisible = box.style.display !== 'none';
      box.style.display = isVisible ? 'none' : 'block';
      if (!isVisible) {
        const sel = document.getElementById('manageDeviceSelect');
        const curId = this.selectedIrDeviceId || sel?.value;
        const dev = (this.inventory.devices || []).find(d => String(d.id) === String(curId));
        if (dev) {
          // opened by the user: edits left unsaved before are dropped, the stored list is shown
          this.devInputsDirty = false;
          if (typeof this.renderDeviceInputs === 'function') this.renderDeviceInputs(dev);
          if (typeof this.updateDeviceStudioPluginTypes === 'function') {
            this.updateDeviceStudioPluginTypes();
          }
          const editDev = this.studioView(dev);
          const isPlugin = !!(editDev.plugin || (editDev.type &&
            (editDev.type.startsWith('plugin:') || this.getPluginForType(editDev.type))));
          const isBt = (editDev.type === 'BT' || editDev.type === 'Bluetooth' || editDev.isBt);
          const isMqtt = (editDev.type === 'MQTT' || editDev.mqttEnabled);
          const isIr = !isPlugin && !isBt && !isMqtt && !this.isNetDevice(editDev);
          const devEditBtBox = document.getElementById('devEditBtReconnectBox');
          if (devEditBtBox) devEditBtBox.style.display = isBt ? 'block' : 'none';
          const devEditTimingsBox = document.getElementById('devEditTimingsBox');
          if (devEditTimingsBox) devEditTimingsBox.style.display = isIr ? 'block' : 'none';
          const blasterBox = document.getElementById('curDevBlasterBox');
          if (blasterBox) blasterBox.style.display = isIr ? 'flex' : 'none';
          const portEl = document.getElementById('curDevPortSelect');
          if (portEl) portEl.value = String(dev.controlPort !== undefined ? dev.controlPort : 7);

          const nameInp = document.getElementById('editDevName');
          const typeInp = document.getElementById('editDevType');
          const mfgInp = document.getElementById('editDevMfg');
          const mdlInp = document.getElementById('editDevModel');
          const iconInp = document.getElementById('editDevIcon');
          if (nameInp) nameInp.value = dev.name || '';
          if (typeInp) {
            const pluginDef = this.getPluginForType(dev.type) || (dev.plugin ? (this.installedPlugins || []).find(p => p.id === dev.plugin) : null);
            const plugId = dev.plugin || pluginDef?.id || (dev.type && dev.type.startsWith('plugin:') ? dev.type.substring(7) : '');
            const targetTypeVal = plugId ? (dev.type && dev.type.startsWith('plugin:') ? dev.type : (pluginDef?.device_definition?.device_type && dev.type.toLowerCase() === pluginDef.device_definition.device_type.toLowerCase() ? dev.type : `plugin:${plugId}`)) : (dev.type || 'IR');
            let opt = typeInp.querySelector(`option[value="${targetTypeVal}"]`) || typeInp.querySelector(`option[value="${dev.type}"]`);
            if (!opt && plugId) {
              let optgroup = document.getElementById('editDevTypePluginGroup');
              if (!optgroup) {
                optgroup = document.createElement('optgroup');
                optgroup.id = 'editDevTypePluginGroup';
                optgroup.label = t('plg_community_plugins');
                typeInp.appendChild(optgroup);
              }
              opt = document.createElement('option');
              opt.value = targetTypeVal;
              opt.textContent = tf('plg_type_option', { name: pluginDef?.device_definition?.display_name || pluginDef?.name || plugId });
              optgroup.appendChild(opt);
            }
            typeInp.value = opt ? opt.value : targetTypeVal;
            if (typeof this.handleEditDeviceTypeChanged === 'function') {
              this.handleEditDeviceTypeChanged(typeInp.value, { ...dev, config: dev.plugins?.[dev.plugin] || dev.config });
            }
          }
          if (mfgInp) mfgInp.value = dev.manufacturer || '';
          if (mdlInp) mdlInp.value = dev.model || '';
          if (iconInp) {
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
            const targetVal = iconMap[rawIcn] || dev.icon || 'tv';
            let opt = Array.from(iconInp.options).find(o => o.value === targetVal || o.value === rawIcn || o.value === dev.icon || o.value === dev.icon?.replace(/\.png$/i, ''));
            if (!opt && dev.icon) {
              opt = document.createElement('option');
              opt.value = dev.icon;
              opt.textContent = this.formatIconDisplayName(dev.icon);
              iconInp.appendChild(opt);
            }
            iconInp.value = opt ? opt.value : (iconMap[rawIcn] || 'tv');
            if (!iconInp.value) iconInp.value = 'generic';
            this.updateBadgeForSelect(iconInp, 'devIconPreviewBadge');
          }
        }
      }
    });
    document.getElementById('editDevType')?.addEventListener('change', (e) => {
      const val = e.target.value;
      const isBt = (val === 'BT');
      const isPlugin = val.startsWith('plugin:') || !!this.getPluginForType(val);
      const isMqtt = (val === 'MQTT');
      const isIr = !isBt && !isPlugin && !isMqtt && val !== 'HTTP' && val !== 'TCP';
      const devEditBtBox = document.getElementById('devEditBtReconnectBox');
      if (devEditBtBox) devEditBtBox.style.display = isBt ? 'block' : 'none';
      const devEditTimingsBox = document.getElementById('devEditTimingsBox');
      if (devEditTimingsBox) devEditTimingsBox.style.display = isIr ? 'block' : 'none';
      const blasterBox = document.getElementById('curDevBlasterBox');
      if (blasterBox) blasterBox.style.display = isIr ? 'flex' : 'none';
      if (typeof this.handleEditDeviceTypeChanged === 'function') {
        const sel = document.getElementById('manageDeviceSelect');
        const devId = this.selectedIrDeviceId || sel?.value;
        const curDev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
        this.handleEditDeviceTypeChanged(val, curDev ? { ...curDev, config: curDev.plugins?.[curDev.plugin] || curDev.config } : null);
      }
    });
    // Inputs table (docs/API.md 3.2): add a row, remove a row; saved with the device details
    document.getElementById('btnAddDevInput')?.addEventListener('click', () => {
      const list = document.getElementById('devInputsList');
      if (!list || this.devInputsReadOnly) return;
      const rows = readInputRows(list);
      rows.push({ name: '', command: '' });
      this.devInputsDirty = true;
      list.innerHTML = renderInputRows(rows, this.devInputsCommands || [], false, this.devInputsMacros || []);
      list.querySelector('.dev-input-row:last-child .dev-input-name')?.focus();
    });
    document.getElementById('devInputsList')?.addEventListener('click', (e) => {
      const btn = e.target.closest?.('.dev-input-remove');
      const list = document.getElementById('devInputsList');
      if (!btn || !list || this.devInputsReadOnly) return;
      const rows = readInputRows(list);
      rows.splice(Number(btn.getAttribute('data-idx')), 1);
      this.devInputsDirty = true;
      list.innerHTML = renderInputRows(rows, this.devInputsCommands || [], false, this.devInputsMacros || []);
    });
    // a typed name or a picked command is an edit the next draw of the same device keeps
    const markInputsDirty = () => { if (!this.devInputsReadOnly) this.devInputsDirty = true; };
    document.getElementById('devInputsList')?.addEventListener('input', markInputsDirty);
    document.getElementById('devInputsList')?.addEventListener('change', markInputsDirty);
    document.getElementById('btnSaveDevDetails')?.addEventListener('click', async () => {
      const sel = document.getElementById('manageDeviceSelect');
      const devId = this.selectedIrDeviceId || sel?.value;
      if (!devId) return;
      this.selectedIrDeviceId = String(devId);
      const curDev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
      const name = document.getElementById('editDevName')?.value.trim();
      const type = curDev?.type || document.getElementById('editDevType')?.value.trim() || 'IR';
      const mfg = document.getElementById('editDevMfg')?.value.trim();
      const model = document.getElementById('editDevModel')?.value.trim();
      const icon = document.getElementById('editDevIcon')?.value.trim();
      const idd = parseInt(document.getElementById('devInterDeviceDelay')?.value, 10);
      const ikd = parseInt(document.getElementById('devInterKeyDelay')?.value, 10);
      const hikd = parseInt(document.getElementById('devHoldInterKeyDelay')?.value, 10);
      const pod = parseInt(document.getElementById('devPowerOnDelay')?.value, 10);
      /* frames an IR press sends after the first: only an IR device shows it; empty sends "",
       * which removes it, so the Hub's default 3 applies (a form post drops null) */
      const timingsShown = document.getElementById('devEditTimingsBox')?.style.display !== 'none';
      const pmrText = (document.getElementById('devPressMinRepeats')?.value ?? '').trim();
      const pmr = parseInt(pmrText, 10);
      const pao = document.getElementById('devIsPowerAlwaysOn')?.checked ? 1 : 0;
      /* only the selected IR transport exposes a blaster choice */
      const blasterShown = document.getElementById('curDevBlasterBox')?.style.display !== 'none';
      const portVal = parseInt(document.getElementById('curDevPortSelect')?.value, 10);
      const controlPort = Number.isInteger(portVal) && portVal >= 0 && portVal <= 7 ? portVal : undefined;
      const hideOnRemote = Boolean(document.getElementById('devHideOnRemote')?.checked);
      const hideInDevicesTab = Boolean(document.getElementById('devHideInDevicesTab')?.checked);
      const btHost = document.getElementById('curDevBtHost')?.value.trim();
      const btAutoRecVal = parseInt(document.getElementById('curDevBtAutoReconnect')?.value, 10);
      const btAutoRec = isNaN(btAutoRecVal) ? 1 : (btAutoRecVal === 0 ? 0 : 1);
      const btDur = parseInt(document.getElementById('curDevBtDuration')?.value, 10);
      const btDly = parseInt(document.getElementById('curDevBtDelay')?.value, 10);
      const btTrigVal = document.getElementById('curDevBtTriggerCmd')?.value || '';
      let btTrigDevId = '';
      let btTrigCmdName = '';
      if (btTrigVal && btTrigVal.includes(':')) {
        const parts = btTrigVal.split(':');
        btTrigDevId = parts[0];
        btTrigCmdName = parts.slice(1).join(':');
      }

      // The type is locked here (editDevType disabled): a save keeps the stored plugin binding.
      // Back to IR is done through the API (plugin: "") only.
      let pluginDef = this.getPluginForType(type) || (curDev?.plugin ? (this.installedPlugins || []).find(p => p.id === curDev.plugin) : null);
      let pluginId = curDev?.plugin || pluginDef?.id || (type && type.startsWith('plugin:') ? type.substring(7) : null);
      let pluginCfg = null;
      let pluginsCfg = null;
      const cfgCards = document.querySelectorAll('#editDevPluginConfigWrap .plug-cfg-card[data-plugin-id]');
      if (cfgCards.length > 0 && (curDev?.plugins || cfgCards.length > 1)) {
        pluginsCfg = curDev?.plugins ? { ...curDev.plugins } : {};
        cfgCards.forEach(card => {
          const pid = card.getAttribute('data-plugin-id');
          if (!pid) return;
          const pfx = (pid === pluginId) ? 'edit_plug_cfg_' : `edit_plug_cfg_${pid}__`;
          const cfg = {};
          card.querySelectorAll(`[id^="${pfx}"]`).forEach(inp => {
            cfg[inp.id.slice(pfx.length)] = pluginInputValue(inp);
          });
          const plug = (this.installedPlugins || []).find(p => p.id === pid);
          if (plug?.device_definition?.config_fields) {
            for (const f of plug.device_definition.config_fields) {
              if (cfg[f.key] === undefined || cfg[f.key] === '') {
                const el = document.getElementById(`${pfx}${f.key}`);
                const val = el ? el.value : undefined;
                if (val !== undefined && val !== '') cfg[f.key] = (f.type === 'number') ? Number(val) : val;
                else if (f.default !== undefined) cfg[f.key] = f.default;
              }
            }
          }
          pluginsCfg[pid] = cfg;
          if (pid === pluginId) pluginCfg = cfg;
        });
      } else if (pluginId) {
        pluginCfg = {};
        document.querySelectorAll('[id^="edit_plug_cfg_"]').forEach(inp => {
          const key = inp.id.replace('edit_plug_cfg_', '');
          pluginCfg[key] = pluginInputValue(inp);
        });
        const plug = (this.installedPlugins || []).find(p => p.id === pluginId);
        if (plug?.device_definition?.config_fields) {
          for (const f of plug.device_definition.config_fields) {
            if (pluginCfg[f.key] === undefined || pluginCfg[f.key] === '') {
              const el = document.getElementById(`edit_plug_cfg_${f.key}`);
              const val = el ? el.value : undefined;
              if (val !== undefined && val !== '') {
                pluginCfg[f.key] = (f.type === 'number') ? Number(val) : val;
              } else if (f.default !== undefined) {
                pluginCfg[f.key] = f.default;
              }
            }
          }
        }
      }

      const stat = document.getElementById('devEditStatus');
      /* the inputs table: sent only when changed, for the device it was drawn for, and never for
       * a Home Assistant device; checked as the Hub checks it */
      const sendInputs = inputsTableToSend({ readOnly: this.devInputsReadOnly, dirty: this.devInputsDirty,
        tableDeviceId: this.devInputsDeviceId, savedDeviceId: devId });
      const inputRows = sendInputs ? readInputRows(document.getElementById('devInputsList')) : null;
      const inputsProblem = inputRows ? checkInputRows(inputRows) : null;
      if (inputsProblem) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(inputsProblem)}</span>`;
        return;
      }
      const delayProblem = deviceDelayError(t('delay_label_inter_device'), idd) || deviceDelayError(t('delay_label_inter_key'), ikd) ||
        deviceDelayError(t('delay_label_hold_inter_key'), hikd) || (pod < 0 ? t('power_on_delay_negative') : null) ||
        (timingsShown && pmrText !== '' && (isNaN(pmr) || pmr < 0 || pmr > 20) ? `${t('press_min_repeats')}: 0-20` : null);
      if (delayProblem) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${delayProblem}</span>`;
        return;
      }
      if (stat) stat.textContent = t('saving_ellipsis');
      try {
        await this.client.saveDeviceDetails({
          deviceId: devId,
          name: name || undefined,
          type: type || undefined,
          plugin: pluginId || undefined,
          config: pluginCfg || undefined,
          plugins: pluginsCfg || undefined,
          manufacturer: mfg || undefined,
          model: model || undefined,
          icon: icon || undefined,
          interDeviceDelay: isNaN(idd) ? 100 : idd,
          interKeyDelay: isNaN(ikd) ? 100 : ikd,
          holdInterKeyDelay: isNaN(hikd) ? 200 : hikd,
          powerOnDelay: isNaN(pod) ? 1500 : pod,
          pressMinRepeats: timingsShown ? (pmrText === '' ? '' : pmr) : undefined,
          isPowerAlwaysOn: pao,
          controlPort: blasterShown ? controlPort : undefined,
          hideOnRemote,
          hideInDevicesTab,
          bdaddr: btHost || undefined,
          btAutoReconnect: btAutoRec,
          btReconnectDurationSec: isNaN(btDur) ? 0 : btDur,
          btReconnectDelaySec: isNaN(btDly) ? -1 : btDly,
          btTriggerDeviceId: btTrigDevId,
          btTriggerCommandName: btTrigCmdName,
          inputs: inputRows ? inputsPayload(inputRows) : undefined
        });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
        this.devInputsDirty = false; // saved: the next draw shows the Hub's list
        await this.refreshData();
        const box = document.getElementById('devEditConfigBox');
        if (box) setTimeout(() => { box.style.display = 'none'; }, 1000);
      } catch (err) {
        if (stat) stat.innerHTML = '<span style="color:var(--danger)">' + escapeHtml(err.message) + '</span>';
      }
    });

    // Bluetooth Host Pairing Controls on Device Setup
    bindBtPagesToProfile(document.getElementById('curDevBtPairProfile'), document.getElementById('curDevBtPairPages'));
    document.getElementById('btnCurDevBtStartPair')?.addEventListener('click', async () => {
      const devId = this.selectedIrDeviceId;
      if (!devId) return;
      const pairProfile = document.getElementById('curDevBtPairProfile')?.value || 'keyboard';
      const pairPages = readBtPages(document.getElementById('curDevBtPairPages'));
      if (pairProfile !== 'ps3' && !pairPages.length) {
        showToast(t('bt_pages_none'), 'error');
        return;
      }
      const helpBox = document.getElementById('curDevBtPairHelp');
      const statusMsg = document.getElementById('curDevBtPairStatusMsg');
      const startBtn = document.getElementById('btnCurDevBtStartPair');
      if (helpBox) helpBox.style.display = 'block';
      if (startBtn) startBtn.disabled = true;
      if (statusMsg) statusMsg.textContent = t('hub_pairing_waiting_device');

      try {
        const initialBtSt = await this.client.getBtStatus().catch(() => null);
        const initialHosts = new Set(((initialBtSt?.hosts) || []).map(h => (h.addr || '').toLowerCase()));
        const profile = document.getElementById('curDevBtPairProfile')?.value || 'keyboard';
        await this.client.setBtPairing(true, 'Harmony Keyboard', devId, profile, pairPages);
        if (profile === 'ps3') showToast(t('bt_discoverable_ps3'), 'success');

        // Start polling for pairing completion. The poll follows pairing mode (host.pairing): a PIN
        // host needs two rounds and pairing mode lasts up to 360 s (390 s with a held PIN request).
        // A failed status read is no end. Without host.pairing ever seen on, the old 92 s apply.
        if (this._btPairPollTimer) clearInterval(this._btPairPollTimer);
        let pollAttempts = 0;
        let seenPairing = false;
        let ticksSincePairingEnded = -1;
        // The PIN box leaves the poll running (window.prompt blocked it, see bt_pin_dialog.js)
        this._btPinDialog ||= createBtPinDialog({
          onSend: (code) => this.client.sendBtPairingPin(code).catch(err => showToast(tf('error_msg', { error: err.message }), 'error')),
          onCancel: () => this.client.cancelBtPairingPin().catch(() => {}),
        });
        const pinDialog = this._btPinDialog;
        pinDialog.close();
        this._btPinPrompted = false;
        const stopPoll = () => {
          clearInterval(this._btPairPollTimer);
          this._btPairPollTimer = null;
          pinDialog.close();
          if (helpBox) helpBox.style.display = 'none';
          if (startBtn) startBtn.disabled = false;
        };
        this._btPairPollTimer = setInterval(async () => {
          pollAttempts++;
          if (pollAttempts > (seenPairing ? 200 : 45)) {
            stopPoll();
            return;
          }
          try {
            const btSt = await this.client.getBtStatus().catch(() => null);
            if (btSt?.host?.pairing === true) {
              seenPairing = true;
              ticksSincePairingEnded = -1;
            } else if (btSt && seenPairing && ticksSincePairingEnded < 0) {
              ticksSincePairingEnded = 0;
            }
            let newlyPairedAddr = '';
            // A legacy PIN host (e.g. a PS3) that refused 0000 asks for the code it shows
            const pin = btSt?.pin;
            const pinName = pin?.name || pin?.addr || t('bluetooth_host_default');
            // _btPinPrompted: the address the box was opened for (false: none). Once per held
            // request: a cancelled or answered box does not come back while the same host waits.
            const pinAddr = String(pin?.addr || '').toLowerCase();
            if (pin?.state === 'waiting') {
              if (this._btPinPrompted !== pinAddr) {
                this._btPinPrompted = pinAddr;
                pinDialog.open(pinName);
              } else if (pinDialog.isOpen()) {
                pinDialog.setName(pinName);
              }
            } else if (btSt) {
              // the request ended (code taken, timeout, host gave up): the box goes, nothing is sent.
              // A failed status read (btSt null) says nothing: the box and what was typed stay.
              this._btPinPrompted = false;
              pinDialog.close();
            }
            if (pin?.state === 'required' && statusMsg) {
              statusMsg.textContent = tf(pin.reason === 'wrong_pin' ? 'bt_pin_wrong' : 'bt_pin_required', { name: pinName });
            }
            // A host in the table is not paired yet: one that refused the PIN stays with paired false.
            // Only a host that was not in the table when pairing started is the new one: a host paired
            // earlier can reconnect by itself during pairing mode. A known host that pairs again gets a
            // new link key and hub_btstack links the device to it (the inventory check below).
            const newHosts = (btSt?.hosts || []).filter(h => h.paired !== false && h.addr &&
              h.addr !== '00:00:00:00:00:00' && !initialHosts.has(h.addr.toLowerCase()));
            const activeAddr = btSt?.host?.connected ? (btSt.host.addr || '').toLowerCase() : '';
            const pick = newHosts.find(h => h.addr.toLowerCase() === activeAddr) || newHosts.find(h => h.connected) || newHosts[0];
            if (pick) newlyPairedAddr = pick.addr;

            if (newlyPairedAddr) {
              clearInterval(this._btPairPollTimer);
              this._btPairPollTimer = null;
              pinDialog.close();
              // Automatically link device to newly paired host
              await this.client.linkBtDevice(newlyPairedAddr, devId);
              await this.refreshData();
              if (statusMsg) {
                statusMsg.innerHTML = `<span style="color:var(--success)">✓ ${tfHtml('paired_and_linked_to', { addr: newlyPairedAddr })}</span>`;
              }
              setTimeout(() => {
                if (helpBox) helpBox.style.display = 'none';
                if (startBtn) startBtn.disabled = false;
                this.updateStudioDeviceView();
              }, 1200);
              return;
            }

            // Fallback: check if inventory was already updated directly
            await this.refreshData();
            const curDev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
            const pairedAddr = curDev ? (curDev.bdaddr || curDev.btHost || '') : '';
            if (pairedAddr) {
              clearInterval(this._btPairPollTimer);
              this._btPairPollTimer = null;
              pinDialog.close();
              if (statusMsg) statusMsg.innerHTML = `<span style="color:var(--success)">✓ ${tfHtml('paired_to', { addr: pairedAddr })}</span>`;
              setTimeout(() => {
                if (helpBox) helpBox.style.display = 'none';
                if (startBtn) startBtn.disabled = false;
                this.updateStudioDeviceView();
              }, 1200);
              return;
            }
            // Pairing mode ended without a new host: a few more ticks for the Hub's own device link
            if (ticksSincePairingEnded >= 0 && ++ticksSincePairingEnded > 3) stopPoll();
          } catch { }
        }, 2000);
      } catch (err) {
        alert(t('could_not_start_bt_pairing', 'Could not start Bluetooth pairing: ') + err.message);
        if (helpBox) helpBox.style.display = 'none';
        if (startBtn) startBtn.disabled = false;
      }
    });

    document.getElementById('btnCurDevBtCancelPair')?.addEventListener('click', async () => {
      if (this._btPairPollTimer) {
        clearInterval(this._btPairPollTimer);
        this._btPairPollTimer = null;
      }
      this._btPinDialog?.close();
      this._btPinPrompted = false;
      const helpBox = document.getElementById('curDevBtPairHelp');
      const startBtn = document.getElementById('btnCurDevBtStartPair');
      if (helpBox) helpBox.style.display = 'none';
      if (startBtn) startBtn.disabled = false;
      try {
        await this.client.setBtPairing(false);
      } catch { }
    });

    document.getElementById('btnCurDevBtConnect')?.addEventListener('click', async () => {
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(this.selectedIrDeviceId));
      const addr = dev ? (dev.bdaddr || dev.btHost || '') : '';
      if (!addr) return alert(t("no_bt_host_linked"));
      try {
        await this.client.connectBt(addr);
        alert(t('connection_cmd_sent', 'Connection command sent to host ') + addr);
        setTimeout(() => this.updateStudioDeviceView(), 1000);
      } catch (err) {
        alert(t('connect_failed', 'Connect failed: ') + err.message);
      }
    });

    document.getElementById('btnCurDevBtDisconnect')?.addEventListener('click', async () => {
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(this.selectedIrDeviceId));
      const addr = dev ? (dev.bdaddr || dev.btHost || '') : '';
      try {
        await this.client.disconnectBt(addr);
        alert(t("disconnect_cmd_sent"));
        setTimeout(() => this.updateStudioDeviceView(), 1000);
      } catch (err) {
        alert(t('disconnect_failed', 'Disconnect failed: ') + err.message);
      }
    });

    document.getElementById('btnCurDevBtUnpair')?.addEventListener('click', async () => {
      const devId = this.selectedIrDeviceId;
      if (!devId) return;
      if (!await showConfirm(t('unpair_bt_host_confirm'), { title: t('unpair_bt_host', 'Unpair Bluetooth Host'), okText: t('unpair', 'Unpair') })) return;
      try {
        await this.client.linkBtDevice('', devId);
        await this.refreshData();
        this.updateStudioDeviceView();
      } catch (err) {
        alert(t('unpair_failed', 'Unpair failed: ') + err.message);
      }
    });

    document.getElementById('btnCurDevBtLinkKnown')?.addEventListener('click', async () => {
      const devId = this.selectedIrDeviceId;
      const addr = document.getElementById('curDevBtKnownHostSelect')?.value;
      if (!devId || !addr) return alert(t("select_known_bt_host"));
      try {
        await this.client.linkBtDevice(addr, devId);
        await this.refreshData();
        this.updateStudioDeviceView();
        alert(t('device_linked_to', 'Device linked to ') + addr);
      } catch (err) {
        alert(t('link_failed', 'Link failed: ') + err.message);
      }
    });

    document.getElementById('btnOpenPowerSeqModal')?.addEventListener('click', () => {
      this.openPowerSequenceModal();
    });
    document.getElementById('btnPowerSeqClose')?.addEventListener('click', () => {
      this.closePowerSequenceModal();
    });
    document.getElementById('btnPowerSeqCancel')?.addEventListener('click', () => {
      this.closePowerSequenceModal();
    });
    document.getElementById('btnPowerSeqSave')?.addEventListener('click', async () => {
      await this.saveDevicePowerSequences();
    });
    document.getElementById('btnAddPowerOnCmd')?.addEventListener('click', () => {
      this.addSequenceStep('powerOnStepsList', 'Command');
    });
    document.getElementById('btnAddPowerOnDelay')?.addEventListener('click', () => {
      this.addSequenceStep('powerOnStepsList', 'Delay');
    });
    document.getElementById('btnAddPowerOffCmd')?.addEventListener('click', () => {
      this.addSequenceStep('powerOffStepsList', 'Command');
    });
    document.getElementById('btnAddPowerOffDelay')?.addEventListener('click', () => {
      this.addSequenceStep('powerOffStepsList', 'Delay');
    });
    document.getElementById('btnCmdEditClose')?.addEventListener('click', () => {
      const modal = document.getElementById('cmdEditModal');
      if (modal) modal.style.display = 'none';
    });
    document.getElementById('btnCmdEditCancel')?.addEventListener('click', () => {
      const modal = document.getElementById('cmdEditModal');
      if (modal) modal.style.display = 'none';
    });
    document.getElementById('btnCmdEditTest')?.addEventListener('click', async () => {
      const devId = document.getElementById('editCmdDevId')?.value;
      const raw = document.getElementById('editCmdPayload')?.value.trim();
      const stat = document.getElementById('cmdEditStatus');
      const modal = document.getElementById('cmdEditModal');
      if (!raw) return alert(t("no_signal_test"));
      if (stat) stat.textContent = t('testing_signal');
      try {
        if (raw.startsWith('0000 ') || raw.startsWith('0000')) {
          /* as a tap of the saved command: the device's pressMinRepeats (none: 3), and the command's own
           * Emitter Port, then the device's IR port (none: all) */
          const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
          const port = Number(document.getElementById('editCmdPort')?.value) || dev?.controlPort || 7;
          await this.client.blastPronto(raw, devId, port, dev?.pressMinRepeats);
        } else if (modal?.dataset?.deviceType === 'BT' && raw !== (modal.dataset.savedCode || '').trim()) {
          // a changed Bluetooth code goes out as typed, as the Custom Bluetooth panel's Test Key
          // sends it; the saved one (also Connect and Disconnect) as the saved command
          const host = modal.dataset.btHost || '';
          if (raw.startsWith('BT:SCRIPT:')) await this.client.runBtScript(raw.substring(10), 35, host);
          else await this.client.sendBtKey(raw, 'tap', host);
        } else {
          const opts = {};
          if (modal?.dataset?.commandId) opts.commandId = modal.dataset.commandId;
          if (modal?.dataset?.transport) opts.transport = modal.dataset.transport;
          if (modal?.dataset?.plugin) opts.plugin = modal.dataset.plugin;
          await this.client.sendCommand(devId, document.getElementById('editCmdName')?.value.trim(), 'tap', opts);
        }
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('blasted_successfully')}</span>`;
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });
    document.getElementById('editCmdType')?.addEventListener('change', (e) => {
      const isIr = (e.target.value !== 'bt' && e.target.value !== 'mqtt');
      const irOpts = document.getElementById('editCmdIrOptions');
      if (irOpts) irOpts.style.display = isIr ? 'grid' : 'none';
    });
    document.getElementById('btnCmdEditSave')?.addEventListener('click', async () => {
      const devId = document.getElementById('editCmdDevId')?.value;
      const oldName = document.getElementById('editCmdOldName')?.value;
      const name = document.getElementById('editCmdName')?.value.trim();
      const modal = document.getElementById('cmdEditModal');
      const devType = modal?.dataset?.deviceType || 'IR';
      let mode = document.getElementById('editCmdType')?.value;
      if (devType === 'BT') mode = 'bt';
      else if (devType === 'MQTT') mode = 'mqtt';
      else if (devType === 'PLUGIN') mode = 'plugin';
      const raw = document.getElementById('editCmdPayload')?.value.trim();
      const repeats = Number(document.getElementById('editCmdRepeats')?.value) || 3;
      const port = Number(document.getElementById('editCmdPort')?.value) || 0;
      const stat = document.getElementById('cmdEditStatus');
      if (!name) return alert(t("enter_cmd_name"));

      if (stat) stat.textContent = t('saving_changes');
      try {
        const payloadData = {
          deviceId: devId,
          name,
          oldName,
          raw,
          mode
        };
        if (mode !== 'bt' && mode !== 'mqtt' && mode !== 'plugin') {
          payloadData.repeats = repeats;
          payloadData.port = port;
        }
        // a command of a combined device keeps the transport (and plugin) it was opened with
        payloadData.commandClass = document.getElementById('editCmdClass')?.value || 'auto';
        if (modal?.dataset?.commandId) payloadData.commandId = modal.dataset.commandId;
        if (modal?.dataset?.transport) payloadData.transport = modal.dataset.transport;
        if (modal?.dataset?.plugin) payloadData.plugin = modal.dataset.plugin;
        await this.client.saveLearnedCommand(payloadData);
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('saved_status')}</span>`;
        setTimeout(() => {
          const modal = document.getElementById('cmdEditModal');
          if (modal) modal.style.display = 'none';
        }, 600);
        await this.refreshData();
        this.renderIrView();
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });
    document.getElementById('btnDeleteCurrentDevice')?.addEventListener('click', async () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      if (!devId) return;
      if (!await showConfirm(t('delete_device_all_cmds_confirm'), { title: t('delete_device', 'Delete Device'), okText: t('delete', 'Delete') })) return;
      try {
        await this.client.deleteDevice(devId);
      } catch (err) {
        const users = deviceUsersOf(err);
        if (users) await showAlert(deviceUsersText(users), { title: t('device_in_use_title', 'Device in use'), icon: '⚠️' });
        else alert(tf('error_msg', { error: err.message }));
        return;
      }
      await this.refreshData();
      this.renderIrView();
    });
    document.getElementById('btnNewDevMacro')?.addEventListener('click', () => {
      this.openDevMacroModal(null, null);
    });
    document.getElementById('btnMacroEditClose')?.addEventListener('click', () => {
      const modal = document.getElementById('devMacroModal');
      if (modal) modal.style.display = 'none';
    });
    document.getElementById('btnMacroEditCancel')?.addEventListener('click', () => {
      const modal = document.getElementById('devMacroModal');
      if (modal) modal.style.display = 'none';
    });
    document.getElementById('btnMacroAddCmdStep')?.addEventListener('click', () => {
      this.addMacroStep('command');
    });
    document.getElementById('btnMacroAddDelayStep')?.addEventListener('click', () => {
      this.addMacroStep('delay');
    });
    document.getElementById('btnMacroSave')?.addEventListener('click', async () => {
      try {
        await this.saveDevMacro(true);
      } catch (err) {
        const stat = document.getElementById('macroEditStatus');
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });
    document.getElementById('btnMacroTest')?.addEventListener('click', () => {
      this.testDevMacro();
    });
  }

  /* "+ Add defaults" in a plugin device's editor: the default_commands of the plugin the studio
     shows that the device does not have yet, each with its range and infrared alternative */
  async addPluginDefaultPresets() {
    const devId = this.selectedIrDeviceId || document.getElementById('manageDeviceSelect')?.value;
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
    if (!dev) return;
    // the plugin the studio shows: on a combined device with two plugins, the one in view (its
    // commands go to it through withCommandTransport), not the device's first plugin
    const view = this.studioView ? this.studioView(dev) : dev;
    const pluginId = view.plugin || (view.type && String(view.type).startsWith('plugin:') ? String(view.type).substring(7) : '');
    const plug = (this.installedPlugins || []).find(p => p.id === pluginId);
    const defCmds = pluginDefaultCommands(plug);
    if (defCmds.length === 0) return alert(t('plg_no_default_cmds'));
    const existingNames = new Set((dev.commands || []).map(c => (typeof c === 'string' ? c : c.name || '').toLowerCase()));
    // sequences last: the Hub refuses one whose steps name a command the device does not have yet
    const missing = defCmds.filter(c => !existingNames.has(c.name.toLowerCase()));
    const toAdd = [...missing.filter(c => c.transport !== 'macro'), ...missing.filter(c => c.transport === 'macro')];
    if (toAdd.length === 0) return alert(t('plg_all_cmds_added'));
    const btn = document.getElementById('btnPlugAddAllPresets');
    if (btn) btn.textContent = t('plg_adding');
    try {
      for (const c of toAdd) {
        // JSON, not the form saveLearnedCommand sends: a form cannot carry the range array
        await this.client.postJson('/api/command-save',
          pluginPresetRequest(c, dev, pluginId, d => this.client.withCommandTransport(d)));
      }
      await this.refreshData();
      const updatedDev = (this.inventory.devices || []).find(d => String(d.id) === String(dev.id));
      if (updatedDev) this.updateStudioDeviceView(updatedDev);
    } catch (err) {
      alert(t('failed_to_save', 'Failed to save: ') + err.message);
    } finally {
      if (btn) btn.textContent = t('plg_add_all');
    }
  }

  /* The presets filter box: the list again, for the plugin the studio shows (a combined device
     with two plugins), as when the device opened */
  filterPluginPresets() {
    const dev = (this.inventory.devices || []).find(d => String(d.id) === String(document.getElementById('manageDeviceSelect')?.value));
    if (dev) this.renderPluginPresetsList(this.studioView ? this.studioView(dev) : dev);
  }
}
