import { HarmonyClient } from '../api.js';
import { getSavedHubs, saveHub, deleteHub, getActiveHub, setActiveHubId } from '../storage.js';
import { RemoteEngine } from '../remote-engine.js';
import { bindBtPagesToProfile } from './bt_pages_ui.js';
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
import { HarmonyAppEventsNav } from './app_events_nav.js';

export class HarmonyAppEventsActions extends HarmonyAppEventsNav {
  bindIrAndSettingsEvents() {
    document.getElementById('btnTestPastedPronto')?.addEventListener('click', async () => {
      const hex = document.getElementById('irdbPaste')?.value.trim();
      const devId = document.getElementById('manageDeviceSelect')?.value;
      if (!hex) return alert(t("enter_pronto_first"));
      const stat = document.getElementById('pasteStatus');
      if (stat) stat.textContent = t('blasting_pronto_code');
      try {
        /* as a tap of a saved command of that device: its pressMinRepeats (none: 3) and its IR port (none: all) */
        const dev = (this.inventory?.devices || []).find(d => String(d.id) === String(devId));
        await this.client.blastPronto(hex, devId, dev?.controlPort || 7, dev?.pressMinRepeats);
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('blasted_successfully')}</span>`;
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });
    document.getElementById('btnSavePastedPronto')?.addEventListener('click', async () => {
      const hex = document.getElementById('irdbPaste')?.value.trim();
      const name = document.getElementById('pasteCmdName')?.value.trim() || 'ProntoCmd';
      const devId = document.getElementById('manageDeviceSelect')?.value;
      if (!hex) return alert(t('enter_pronto_first', 'Enter Pronto Hex first'));
      const stat = document.getElementById('pasteStatus');
      if (stat) stat.textContent = t('saving_ellipsis');
      try {
        await this.client.saveLearnedCommand({ deviceId: devId, name, raw: hex, mode: 'raw' });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('saved_to_device')}</span>`;
        await this.refreshData();
        this.renderIrView();
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });

    // Bluetooth Custom & Macro Actions
    document.querySelectorAll('.btn-bt-chip').forEach(btn => {
      btn.addEventListener('click', () => {
        const name = btn.getAttribute('data-name');
        const code = btn.getAttribute('data-code');
        const nameEl = document.getElementById('btCustomCmdName');
        const codeEl = document.getElementById('btCustomCmdCode');
        if (nameEl) nameEl.value = name;
        if (codeEl) codeEl.value = code;
      });
    });

    document.getElementById('btnTestBtCustom')?.addEventListener('click', async () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
      const code = document.getElementById('btCustomCmdCode')?.value.trim();
      const stat = document.getElementById('btCustomStatus');
      if (!code) return alert(t('enter_hid_code_first', 'Enter HID code or script first'));
      if (stat) stat.textContent = t('testing_bt_key');
      try {
        if (code.startsWith('BT:SCRIPT:')) {
          await this.client.runBtScript(code.substring(10), 35, dev?.bdaddr || dev?.btHost || '');
        } else {
          await this.client.sendBtKey(code, 'tap', dev?.bdaddr || dev?.btHost || '');
        }
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('key_sent_successfully')}</span>`;
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });

    document.getElementById('btnSaveBtCustom')?.addEventListener('click', async () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      const name = document.getElementById('btCustomCmdName')?.value.trim();
      const code = document.getElementById('btCustomCmdCode')?.value.trim();
      const stat = document.getElementById('btCustomStatus');
      if (!name || !code) return alert(t('enter_cmd_name_and_code', 'Enter command name and HID code / script'));
      if (stat) stat.textContent = t('saving_command');
      try {
        await this.client.saveLearnedCommand({ deviceId: devId, name, raw: code, mode: 'raw' });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('saved_to_device')}</span>`;
        await this.refreshData();
        this.renderIrView();
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });

    // MQTT Command Actions
    document.querySelectorAll('.btn-mqtt-chip').forEach(btn => {
      btn.addEventListener('click', () => {
        const cmd = btn.getAttribute('data-cmd');
        const nameEl = document.getElementById('mqttNewCmdName');
        if (nameEl) {
          nameEl.value = cmd;
          const devId = document.getElementById('manageDeviceSelect')?.value;
          const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
          if (dev) this.updateMqttTopicPreview(dev);
        }
      });
    });

    document.getElementById('mqttNewCmdName')?.addEventListener('input', () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      const dev = (this.inventory.devices || []).find(d => String(d.id) === String(devId));
      if (dev) this.updateMqttTopicPreview(dev);
    });

    document.getElementById('btnTestNewMqttCmd')?.addEventListener('click', async () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      const cmdName = document.getElementById('mqttNewCmdName')?.value.trim();
      const stat = document.getElementById('mqttNewCmdStatus');
      if (!cmdName) return alert(t('enter_mqtt_cmd_name_first', 'Enter MQTT command name first'));
      if (stat) stat.textContent = t('sending_test_command');
      try {
        /* MQTT v2: the command goes through the device path and reaches MQTT as a button event */
        await this.client.sendCommand(devId, cmdName);
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('test_command_sent')}</span>`;
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });

    document.getElementById('btnSaveNewMqttCmd')?.addEventListener('click', async () => {
      const devId = document.getElementById('manageDeviceSelect')?.value;
      const cmdName = document.getElementById('mqttNewCmdName')?.value.trim();
      const stat = document.getElementById('mqttNewCmdStatus');
      if (!cmdName) return alert(t('enter_mqtt_cmd_name', 'Enter MQTT command name'));
      if (stat) stat.textContent = t('saving_mqtt_command');
      try {
        await this.client.saveLearnedCommand({ deviceId: devId, name: cmdName, raw: `G:MQTT:${cmdName}`, mode: 'raw' });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('saved_to_device')}</span>`;
        await this.refreshData();
        this.renderIrView();
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${tfHtml('error_msg', { error: err.message })}</span>`;
      }
    });

    document.getElementById('btnRemoteGoEnableRf')?.addEventListener('click', async () => {
      try {
        await this.client.toggleRfService(true);
        await this.loadRemoteView();
      } catch (e) {
        alert(t('enable_rf_failed', 'Enable RF failed: ') + e.message);
      }
    });

    // IR Wizard Actions
    document.getElementById('irdbSource')?.addEventListener('change', (e) => {
      const src = e.target.value;
      const pathInp = document.getElementById('irdbPath');
      if (pathInp) pathInp.dataset.source = src;
      const harmonyPanel = document.getElementById('harmonySearchPanel');
      const legacyPanel = document.getElementById('legacyDbSearchPanel');
      if (harmonyPanel && legacyPanel) {
        if (src === 'harmony') {
          harmonyPanel.style.display = 'block';
          legacyPanel.style.display = 'none';
        } else {
          harmonyPanel.style.display = 'none';
          legacyPanel.style.display = 'block';
        }
      }
    });
    document.getElementById('btnCreateNewDevice')?.addEventListener('click', () => this.submitNewDeviceProfile());
    document.getElementById('irdbLoadIndex')?.addEventListener('click', () => this.searchIrdb());
    document.getElementById('irdbFetch')?.addEventListener('click', () => this.fetchSelectedIrdbFile());
    document.getElementById('irdbParsePaste')?.addEventListener('click', () => this.parsePastIrdb());
    document.getElementById('irdbSaveBtn')?.addEventListener('click', () => this.saveSelectedIrdbCommands());
    document.getElementById('wizardCapture')?.addEventListener('click', () => this.captureIrSignal());
    document.getElementById('wizardLearnTest')?.addEventListener('click', () => this.testLearnedIrSignal());
    document.getElementById('wizardSaveBtn')?.addEventListener('click', () => this.saveLearnedIrCommand());
    document.getElementById('wizardTest')?.addEventListener('click', () => this.sendVerifyTestCommand());

    // Bulk IR Lab Actions
    document.getElementById('labCandidatesBtn')?.addEventListener('click', () => this.findLabCandidates());
    document.getElementById('labScan')?.addEventListener('click', () => this.loadLabCommands());
    document.getElementById('labStored')?.addEventListener('click', () => this.useStoredLabCommands());
    document.getElementById('labClear')?.addEventListener('click', () => this.clearLabQueue());
    document.getElementById('labSelectAll')?.addEventListener('click', () => this.setLabSelections(true));
    document.getElementById('labSelectNone')?.addEventListener('click', () => this.setLabSelections(false));
    document.getElementById('labDropUnchecked')?.addEventListener('click', () => this.dropUncheckedLab());
    document.getElementById('labImport')?.addEventListener('click', () => this.importLabSelected());
    document.getElementById('labRun')?.addEventListener('click', () => this.runLabQueue());
    document.getElementById('labStop')?.addEventListener('click', () => this.stopLabQueue());

    // Remote skins fallback handler


    // Bluetooth View Actions
    document.getElementById('btPairToggleBtn')?.addEventListener('click', () => this.toggleBtPairing());
    bindBtPagesToProfile(document.getElementById('btPairProfile'), document.getElementById('btPairPages'));
    document.getElementById('btPinSendBtn')?.addEventListener('click', () => this.sendBtPairingPin(false));
    document.getElementById('btPinCancelBtn')?.addEventListener('click', () => this.sendBtPairingPin(true));
    document.getElementById('btPinInput')?.addEventListener('keydown', (e) => { if (e.key === 'Enter') this.sendBtPairingPin(false); });
    document.getElementById('btDisconnBtn')?.addEventListener('click', () => this.client.disconnectBt());
    document.getElementById('btRefreshBtn')?.addEventListener('click', () => this.loadBtView());
    document.getElementById('btReleaseAll')?.addEventListener('click', () => {
      const tgt = (document.getElementById('btTargetHostSelect')?.value || '').trim();
      this.client.sendBtKey('release_all', 'tap', tgt);
      this.appendBtLog(tgt ? tf('bt_log_released_all_on', { target: tgt }) : t('bt_log_released_all'));
    });
    document.getElementById('btSendTextBtn')?.addEventListener('click', () => this.sendBtDirectText());
    document.getElementById('btClearTextBtn')?.addEventListener('click', () => {
      const el = document.getElementById('btDirectText');
      if (el) el.value = '';
    });
    document.getElementById('btRunScriptBtn')?.addEventListener('click', () => this.runBtMacroScript());
    document.getElementById('btSaveCommandBtn')?.addEventListener('click', () => this.saveBtMacroCommand());
    document.getElementById('btClearLogBtn')?.addEventListener('click', () => {
      const el = document.getElementById('btLog');
      if (el) el.textContent = t('log_cleared');
    });

    // Bluetooth Virtual Mouse & Touchpad
    this.setupBtTouchpad();

    // Harmony Archive IR Database Search
    this.setupHarmonyArchiveSearch();

    // Virtual Keyboard Buttons
    document.querySelectorAll('.kb-key').forEach(btn => {
      btn.addEventListener('click', async () => {
        await this.remoteEngine.triggerHaptic();
        const mod = btn.getAttribute('data-mod');
        if (mod) {
          this.kbMods[mod] = !this.kbMods[mod];
          btn.classList.toggle('kb-on', this.kbMods[mod]);
          return;
        }
        const key = btn.getAttribute('data-key');
        if (key) {
          let code = key;
          const mods = [];
          if (this.kbMods.ctrl) mods.push('ctrl');
          if (this.kbMods.shift) mods.push('shift');
          if (this.kbMods.alt) mods.push('alt');
          if (this.kbMods.win) mods.push('win');
          if (mods.length) code = `${mods.join('+')}+${key}`;
          const tgt = (document.getElementById('btTargetHostSelect')?.value || '').trim();
          try {
            await this.client.sendBtKey(code, 'tap', tgt);
            this.appendBtLog(tgt ? tf('bt_log_key_sent_to', { key: code, target: tgt }) : tf('bt_log_key_sent', { key: code }));
          } catch (err) {
            console.warn('BT Key send error:', err);
            this.appendBtLog(tf('bt_log_key_failed', { key: code, error: err.message || err }));
          }
          if (mods.length) {
            this.kbMods = { ctrl: false, shift: false, alt: false, win: false };
            document.querySelectorAll('.kb-mod').forEach(m => m.classList.remove('kb-on'));
          }
        }
      });
    });

    // Homatics B25 Buttons
    document.querySelectorAll('.b25-hotspot').forEach(btn => {
      btn.addEventListener('click', () => {
        const btnId = btn.getAttribute('data-btn');
        if (btnId) this.selectB25Button(btnId, true);
      });
    });
    document.getElementById('b25ActivitySelect')?.addEventListener('change', () => {
      this.updateB25ButtonStates();
      this.selectB25Button(this.b25SelectedBtn || 'power', false);
    });
    document.getElementById('b25ActionType')?.addEventListener('change', () => this.toggleB25ActionFields());
    document.querySelectorAll('.b25-stage-tab').forEach(btn => {
      btn.addEventListener('click', () => this.switchB25Stage(btn.getAttribute('data-stage')));
    });
    document.getElementById('b25ApplyBtn')?.addEventListener('click', () => this.applyB25Mapping());
    document.getElementById('b25ClearBtn')?.addEventListener('click', () => this.clearB25Mapping());
    document.getElementById('b25ClearMapBtn')?.addEventListener('click', () => this.clearAllB25Mappings());
    document.getElementById('b25SaveAllBtn')?.addEventListener('click', () => this.saveAllB25Mappings());
    document.getElementById('b25RunPresetBtn')?.addEventListener('click', () => this.autoMapB25Preset());
    document.getElementById('b25ScanBtn')?.addEventListener('click', () => this.scanB25Remote());
    document.getElementById('b25PairBtn')?.addEventListener('click', () => this.pairB25Remote());
    document.getElementById('b25UnpairBtn')?.addEventListener('click', () => this.unpairB25Remote());
    document.getElementById('b25RefreshBtn')?.addEventListener('click', () => this.loadRemotesView());

    // Harmony Remote Buttons
    document.querySelectorAll('.remote-hotspot').forEach(btn => {
      btn.addEventListener('click', () => {
        const btnId = btn.getAttribute('data-btn');
        if (btnId) this.selectRemoteButton(btnId, true);
      });
    });
    document.getElementById('remoteActivitySelect')?.addEventListener('change', (e) => {
      this.remoteSelectedActivityId = e.target.value;
      this.updateRemoteButtonStates();
      this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
      this.renderRemoteScreenButtons();
    });
    document.getElementById('remoteContextModeSelect')?.addEventListener('change', (e) => {
      this.remoteContextMode = e.target.value;
      const isDev = this.remoteContextMode === 'device';
      const isLayer = this.remoteContextMode === 'layer';
      const aW = document.getElementById('remoteActivitySelectWrap');
      const dW = document.getElementById('remoteDeviceSelectWrap');
      const lW = document.getElementById('remoteLayerSelectWrap');
      if (aW) aW.style.display = (!isDev && !isLayer) ? 'block' : 'none';
      if (dW) dW.style.display = isDev ? 'block' : 'none';
      if (lW) lW.style.display = isLayer ? 'block' : 'none';
      this.updateRemoteButtonStates();
      this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
      this.renderRemoteScreenButtons();
    });
    document.getElementById('remoteLayerSelect')?.addEventListener('change', (e) => {
      this.remoteSelectedLayer = e.target.value;
      this.updateRemoteButtonStates();
      this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
    });
    document.getElementById('btnRemoteAddLayer')?.addEventListener('click', () => this.createRemoteLayer());
    document.getElementById('btnRemoteRenameLayer')?.addEventListener('click', () => this.renameRemoteLayer());
    document.getElementById('btnRemoteDelLayer')?.addEventListener('click', () => this.deleteRemoteLayer());
    document.querySelectorAll('.remote-stage-tab').forEach(btn => {
      btn.addEventListener('click', () => this.switchRemoteBtnStage(btn.getAttribute('data-stage')));
    });
    document.getElementById('remoteLayerOnDevice')?.addEventListener('change', () => this.updateRemoteLayerCommandDropdown('On'));
    document.getElementById('remoteLayerOffDevice')?.addEventListener('change', () => this.updateRemoteLayerCommandDropdown('Off'));
    document.getElementById('remoteDeviceSelect')?.addEventListener('change', (e) => {
      this.remoteSelectedDeviceId = e.target.value;
      this.updateRemoteButtonStates();
      this.selectRemoteButton(this.remoteSelectedBtn || 'Select', false);
      this.renderRemoteScreenButtons();
    });
    document.getElementById('btnRemoteAddScreenBtn')?.addEventListener('click', () => this.addRemoteScreenButton());
    document.getElementById('remoteActionType')?.addEventListener('change', () => this.toggleRemoteActionFields());
    document.getElementById('remoteTargetDevice')?.addEventListener('change', () => this.updateRemoteCommandDropdown());
    document.getElementById('remoteApplyBtn')?.addEventListener('click', () => this.applyRemoteMapping());
    document.getElementById('remoteClearBtn')?.addEventListener('click', () => this.clearRemoteMapping());
    document.getElementById('remoteClearMapBtn')?.addEventListener('click', () => this.clearAllRemoteMappings());
    document.getElementById('remoteSaveAllBtn')?.addEventListener('click', () => this.saveAllRemoteMappings());
    document.getElementById('remotePushRemoteBtn')?.addEventListener('click', () => this.pushRemoteConfiguration());
    document.getElementById('remoteRunPresetBtn')?.addEventListener('click', () => this.autoMapRemotePreset());
    document.getElementById('remoteRunNumpadPresetBtn')?.addEventListener('click', () => this.autoMapRemoteNumbers());
    document.getElementById('rfPairBtn')?.addEventListener('click', () => this.pairRfRemote(0));
    document.getElementById('rfStopPairBtn')?.addEventListener('click', () => this.stopPairRfRemote());
    document.getElementById('rfUnpairBtn')?.addEventListener('click', () => this.unpairRfRemote());
    document.getElementById('rfRefreshBtn')?.addEventListener('click', () => this.refreshRfStatus());
    document.getElementById('rfConfigModalClose')?.addEventListener('click', () => this.closeRfConfigModal());
    document.getElementById('rfConfigCancelBtn')?.addEventListener('click', () => this.closeRfConfigModal());
    document.getElementById('rfConfigSaveBtn')?.addEventListener('click', () => this.saveRfConfig());
    // The banner's "Update Hub" button installs the update (same confirm, overlay and restart
    // wait as Install Update on the System page), instead of only opening that page.
    // a release for the release bundle only (checkBanners sets bannerReleaseUrl): its page
    document.getElementById('btnHubUpdateBanner')?.addEventListener('click', () => {
      if (this.bannerReleaseUrl) window.open(this.bannerReleaseUrl, '_blank', 'noopener');
      else this.installSoftwareUpdate();
    });
    // the next major version's banner (v4 on a v3 Hub), dismissed for that version
    document.getElementById('btnHubUpdateDismiss')?.addEventListener('click', () => {
      try { localStorage.setItem('hng_next_major_dismissed', this.bannerNextMajor || ''); } catch (_) { }
      const banner = document.getElementById('hubUpdateBanner');
      if (banner) banner.style.display = 'none';
    });
    document.getElementById('btnPushConfigToRemote')?.addEventListener('click', () => this.pushConfigToRemote());
    document.getElementById('rfCopySlotMappingBtn')?.addEventListener('click', () => this.copySlotMappings());
    document.getElementById('rfCopySlotCloseBtn')?.addEventListener('click', () => this.closeCopySlotModal());
    document.getElementById('rfCopySlotCancelBtn')?.addEventListener('click', () => this.closeCopySlotModal());
    document.getElementById('rfCopySlotConfirmBtn')?.addEventListener('click', () => this.confirmCopySlotModal());
    document.getElementById('rfCopySourceSelect')?.addEventListener('change', () => this.updateCopySlotNote());
    document.getElementById('remoteActNumpadEnabled')?.addEventListener('change', (e) => {
      const actId = this.remoteSelectedActivityId || '-1';
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      if (e.target.checked) delete this.remoteMapData.activities[actId].numpadDisabled;
      else this.remoteMapData.activities[actId].numpadDisabled = true;
      this.updateRemoteButtonStates();
    });
    document.getElementById('remoteActNumpadFirst')?.addEventListener('change', (e) => {
      const actId = this.remoteSelectedActivityId || '-1';
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      if (e.target.checked) this.remoteMapData.activities[actId].numpadFirst = true;
      else delete this.remoteMapData.activities[actId].numpadFirst;
    });
    document.getElementById('remoteActNumpadDevice')?.addEventListener('change', (e) => {
      const actId = this.remoteSelectedActivityId || '-1';
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      if (e.target.value) this.remoteMapData.activities[actId].numpadDevice = e.target.value;
      else delete this.remoteMapData.activities[actId].numpadDevice;
    });
    document.getElementById('remoteFavEnabledChk')?.addEventListener('change', (e) => {
      const actId = this.remoteSelectedActivityId || '-1';
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      this.remoteMapData.activities[actId].favoritesEnabled = Boolean(e.target.checked);
      this.renderRemoteFavorites();
    });
    document.getElementById('remoteFavIconOnlyChk')?.addEventListener('change', (e) => {
      const actId = this.remoteSelectedActivityId || '-1';
      if (!this.remoteMapData.activities) this.remoteMapData.activities = {};
      if (!this.remoteMapData.activities[actId]) this.remoteMapData.activities[actId] = {};
      this.remoteMapData.activities[actId].favoritesIconOnly = Boolean(e.target.checked);
      this.renderRemoteFavorites();
    });
    document.getElementById('btnRemoteAddFavorite')?.addEventListener('click', () => this.addRemoteFavorite());

    // MQTT Actions
    document.getElementById('mqttSaveBtn')?.addEventListener('click', () => this.saveMqttSettings());

    // Home Assistant Action Builder Events
    document.getElementById('haHelperDevice')?.addEventListener('change', async () => {
      await this.updateHaHelperCommandsDropdown();
      this.updateHaActionYaml();
    });

    const addHaCmd = () => {
      const sel = document.getElementById('haHelperCommandSelect');
      const cmd = sel?.value;
      if (cmd) {
        if (!this.haHelperQueue) this.haHelperQueue = [];
        this.haHelperQueue.push(cmd);
        this.renderHaHelperQueue();
        this.updateHaActionYaml();
      }
    };

    document.getElementById('btnHaHelperAddCmd')?.addEventListener('click', addHaCmd);
    document.getElementById('haHelperCommandSelect')?.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        addHaCmd();
      }
    });

    document.getElementById('btnHaHelperClearCmds')?.addEventListener('click', () => {
      this.haHelperQueue = [];
      this.renderHaHelperQueue();
      this.updateHaActionYaml();
    });

    ['haHelperDelay', 'haHelperHold', 'haHelperRepeats'].forEach(id => {
      document.getElementById(id)?.addEventListener('input', () => this.updateHaActionYaml());
    });
    document.getElementById('haHelperIndentCheck')?.addEventListener('change', () => this.updateHaActionYaml());
    document.getElementById('haHelperUseIdCheck')?.addEventListener('change', () => this.updateHaActionYaml());

    document.getElementById('btnHaHelperCopy')?.addEventListener('click', () => this.copyHaActionYaml());
    document.getElementById('btnHaHelperTest')?.addEventListener('click', () => this.testHaActionSequence());

    // Network Actions
    document.getElementById('ethModeSelect')?.addEventListener('change', (e) => {
      const f = document.getElementById('ethStaticFields');
      if (f) f.style.display = e.target.value === 'static' ? 'block' : 'none';
    });
    document.querySelectorAll('.btn-save-eth').forEach(b => {
      b.addEventListener('click', () => this.saveEthernetConfig(b.getAttribute('data-apply')));
    });
    document.querySelectorAll('.btn-save-wifi').forEach(b => {
      b.addEventListener('click', () => this.saveWifiConfig(b.getAttribute('data-apply')));
    });
    document.getElementById('btnWifiScan')?.addEventListener('click', () => this.scanWifiNetworks());
    document.getElementById('btnWifiCountryApply')?.addEventListener('click', () => this.applyWifiCountry());
    document.getElementById('btnWifiTest')?.addEventListener('click', () => this.testWifiConfig());
    document.addEventListener('click', (e) => {
      const dd = document.getElementById('wifiScanDropdown');
      if (dd && dd.style.display !== 'none' && !e.target.closest('#wifiScanDropdown') && !e.target.closest('#btnWifiScan')) {
        dd.style.display = 'none';
      }
    });

    // Backup & Restore Actions
    document.querySelectorAll('.btn-backup-export').forEach(b => {
      b.addEventListener('click', () => this.exportBackupItem(b.getAttribute('data-target')));
    });
    document.getElementById('importFile')?.addEventListener('change', (e) => {
      const file = e.target.files && e.target.files[0];
      if (!file) return;
      const reader = new FileReader();
      reader.onload = () => {
        const box = document.getElementById('backupPayload');
        if (box) box.value = reader.result || '';
      };
      reader.readAsText(file);
    });
    document.getElementById('btnRestoreBackup')?.addEventListener('click', () => this.restoreBackupPayload());

    // System Actions
    document.getElementById('btnSaveDebug')?.addEventListener('click', () => this.saveDebugLogging());
    /* The checkbox does not save by itself: ticking it before the admin fields are filled used to
     * enable authentication with a default account. Save Admin Account applies both. */
    document.getElementById('btnSaveAuth')?.addEventListener('click', () => this.saveWebUiAuth());
    document.getElementById('btnAddNonAdminUser')?.addEventListener('click', () => this.addNonAdminUser());
    document.getElementById('btnSaveHubName')?.addEventListener('click', async () => {
      const nameInp = document.getElementById('hubCustomNameInput');
      const newName = nameInp?.value.trim();
      const stat = document.getElementById('hubNameStatus');
      if (!newName) return;
      if (stat) stat.textContent = t('saving_ellipsis');
      try {
        await this.client.saveSettings({ hub_name: newName });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
        const label = document.getElementById('activeHubLabel');
        if (label) label.textContent = newName;
        const ovLbl = document.getElementById('ovActiveHubLabel');
        if (ovLbl) ovLbl.textContent = tf('active_name', { name: newName });
        if (this.activeHub) this.activeHub.name = newName;
      } catch (err) {
        if (stat) stat.innerHTML = '<span style="color:var(--danger)">' + escapeHtml(err.message) + '</span>';
      }
    });
    document.getElementById('btnSaveHubSettings')?.addEventListener('click', async () => {
      const ntp_server = document.getElementById('hubNtpServerInput')?.value.trim();
      const timezone = (document.getElementById('hubTimezoneSelect') || document.getElementById('hubTimezoneInput'))?.value.trim();
      const led_mode = document.getElementById('hubLedModeSelect')?.value;
      const mdns_enabled = document.getElementById('hubMdnsEnabled')?.checked ? 1 : 0;
      const legacy_enabled = document.getElementById('hubLegacyEnabled')?.checked ? 1 : 0;
      const stat = document.getElementById('hubSettingsStatus');
      if (stat) stat.textContent = t('saving_ellipsis');
      try {
        await this.client.saveSettings({ ntp_server, timezone, led_mode, mdns_enabled, legacy_enabled });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">${t('saved_applied')}</span>`;
        setTimeout(() => { if (stat) stat.textContent = ''; }, 3000);
      } catch (err) {
        if (stat) stat.innerHTML = '<span style="color:var(--danger)">' + escapeHtml(err.message) + '</span>';
      }
    });
    document.getElementById('btnAutoDetectTz')?.addEventListener('click', () => {
      const tzEl = document.getElementById('hubTimezoneSelect') || document.getElementById('hubTimezoneInput');
      if (!tzEl) return;
      try {
        const detected = Intl.DateTimeFormat().resolvedOptions().timeZone;
        if (!detected) return;
        let matched = false;
        const city = detected.split('/').pop().replace(/_/g, ' ');
        for (const opt of tzEl.options) {
          if (opt.textContent.includes(city) || opt.value === detected) {
            opt.selected = true;
            matched = true;
            break;
          }
        }
        if (!matched) {
          tzEl.value = detected;
          if (!tzEl.value) {
            const opt = document.createElement('option');
            opt.value = detected;
            opt.textContent = tf('auto_detected_value', { value: detected });
            opt.selected = true;
            tzEl.appendChild(opt);
          }
        }
        const stat = document.getElementById('hubSettingsStatus');
        if (stat) {
          stat.innerHTML = `<span style="color:var(--text-muted)">${tfHtml('detected_value', { value: detected })}</span>`;
          setTimeout(() => { if (stat) stat.textContent = ''; }, 3000);
        }
      } catch { }
    });
    document.getElementById('updateCheck')?.addEventListener('click', () => this.checkSoftwareUpdate());
    document.getElementById('updateInstall')?.addEventListener('click', () => this.installSoftwareUpdate());
    document.getElementById('updateChannel')?.addEventListener('change', (e) => this.changeUpdateChannel(e.target));
    document.getElementById('updateDevChoose')?.addEventListener('click', () => this.chooseDevBuild());
    document.getElementById('updateDevRefresh')?.addEventListener('click', () => this.loadDevBuilds());
    document.getElementById('updateRefresh')?.addEventListener('click', () => this.showSoftwareVersions());
    if (this.isNative) {
      document.getElementById('btnSyncIconsHub')?.addEventListener('click', () => this.syncIconPack('hub'));
      document.getElementById('btnSyncIconsOta')?.addEventListener('click', () => this.syncIconPack('ota'));
      document.getElementById('btnClearIconCache')?.addEventListener('click', () => this.clearLocalIconCache());
    }
    document.getElementById('btnRediscover')?.addEventListener('click', () => this.rediscoverMqtt());
    document.getElementById('btnRebootHub')?.addEventListener('click', () => this.rebootHub());
    this.setupFactoryResetModal();
    this.initAuthUI();
    document.getElementById('btnToggleRfSvc')?.addEventListener('click', () => this.toggleRfService());
    document.getElementById('btnToggleBtSvc')?.addEventListener('click', () => this.toggleBtService());
    document.getElementById('btnRefreshLogs')?.addEventListener('click', () => this.refreshLogs());
    document.getElementById('sysLogSource')?.addEventListener('change', () => this.refreshLogs());
    document.getElementById('sysLogAutoRefresh')?.addEventListener('change', (e) => {
      if (e.target.checked) {
        this.logInterval = setInterval(() => this.refreshLogs(), 3000);
      } else if (this.logInterval) {
        clearInterval(this.logInterval);
        this.logInterval = null;
      }
    });

    // Overview Quick Settings
    document.getElementById('btnOvSaveMqtt')?.addEventListener('click', async () => {
      const host = document.getElementById('ovMqttHost')?.value.trim();
      const port = Number(document.getElementById('ovMqttPort')?.value) || 1883;
      const baseTopic = document.getElementById('ovMqttTopic')?.value.trim() || 'harmony/hub';
      const stat = document.getElementById('ovMqttSaveStatus');
      if (stat) stat.textContent = t('saving_ellipsis');
      try {
        await this.client.saveMqtt({ host, port, baseTopic, enabled: 1 });
        if (stat) stat.innerHTML = `<span style="color:var(--success)">${t('saved_status')}</span>`;
        setTimeout(() => this.loadDashboard(), 1000);
      } catch (err) {
        if (stat) stat.innerHTML = `<span style="color:var(--danger)">${escapeHtml(err.message)}</span>`;
      }
    });
    document.getElementById('btnOvRefreshHub')?.addEventListener('click', async () => {
      await this.refreshData();
      if (this.currentTab === 'overview') this.loadDashboard();
    });
    document.getElementById('btnOvRebootHub')?.addEventListener('click', () => this.rebootHub());
    document.getElementById('btnAddHub')?.addEventListener('click', () => this.openAddHubModal());
    document.getElementById('btnRefreshDisk')?.addEventListener('click', () => this.refreshDiskSpace());

    // Icon Browse Buttons & Live Preview Updates
    document.getElementById('btnBrowseActIcons')?.addEventListener('click', () => this.openIconPicker('actEditIcon', 'actIconPreviewBadge'));
    document.getElementById('btnBrowseDevIcons')?.addEventListener('click', () => this.openIconPicker('editDevIcon', 'devIconPreviewBadge'));
    document.getElementById('btnBrowseNewDevIcons')?.addEventListener('click', () => this.openIconPicker('newDeviceIcon', 'newDevIconPreviewBadge'));

    document.getElementById('actEditIcon')?.addEventListener('change', (e) => this.updateBadgeForSelect(e.target, 'actIconPreviewBadge'));
    document.getElementById('editDevIcon')?.addEventListener('change', (e) => this.updateBadgeForSelect(e.target, 'devIconPreviewBadge'));
    document.getElementById('newDeviceIcon')?.addEventListener('change', (e) => this.updateBadgeForSelect(e.target, 'newDevIconPreviewBadge'));

    // Icon Picker Modal
    const iconModal = document.getElementById('iconPickerModal');
    const closeIconModal = () => { if (iconModal) iconModal.style.display = 'none'; };
    document.getElementById('btnIconPickerClose')?.addEventListener('click', closeIconModal);
    document.getElementById('btnIconPickerCancel')?.addEventListener('click', closeIconModal);

    const iconSearch = document.getElementById('iconPickerSearch');
    if (iconSearch) {
      let iconSearchTimer = null;
      iconSearch.addEventListener('input', (e) => {
        clearTimeout(iconSearchTimer);
        iconSearchTimer = setTimeout(() => {
          this.renderIconPickerGrid(e.target.value);
        }, 120);
      });
    }
    document.getElementById('btnIconPickerClearSearch')?.addEventListener('click', () => {
      if (iconSearch) iconSearch.value = '';
      this.renderIconPickerGrid('');
    });

    document.querySelectorAll('.icon-cat-pill').forEach(pill => {
      pill.addEventListener('click', () => {
        const cat = pill.getAttribute('data-cat') || 'all';
        this.currentIconCategory = cat;
        document.querySelectorAll('.icon-cat-pill').forEach(p => {
          p.classList.toggle('btn-primary', p === pill);
          p.classList.toggle('btn-ghost', p !== pill);
        });
        this.renderIconPickerGrid(iconSearch ? iconSearch.value : '');
      });
    });

    // Custom Icon Upload & Canvas Resize (40x40 PNG client-side to prevent Hub RAM OOM)
    let rawIconImage = null;

    const checkCustomIconNameStatus = () => {
      const nameInput = document.getElementById('customIconNameInput');
      const statusEl = document.getElementById('customIconNameStatus');
      if (!nameInput || !statusEl) return { exists: false, cleanName: '' };
      const raw = nameInput.value.trim();
      if (!raw) {
        statusEl.innerHTML = '';
        return { exists: false, cleanName: '' };
      }
      const cleanName = raw.toLowerCase().replace(/[^a-z0-9_-]/g, '_');
      const key1 = cleanName;
      const key2 = `${cleanName}.png`;
      const key3 = `custom_${cleanName}`;
      const key4 = `custom_${cleanName}.png`;

      const existsInCustom = this.customIconMap && (
        this.customIconMap.has(key1) || this.customIconMap.has(key2) ||
        this.customIconMap.has(key3) || this.customIconMap.has(key4)
      );
      const existsInAll = (this.availableIcons || []).some(fn => {
        const c = String(fn).split('/').pop().trim().toLowerCase();
        return c === key1 || c === key2 || c === key3 || c === key4;
      });

      const exists = existsInCustom || existsInAll;
      if (exists) {
        statusEl.innerHTML = `<span class="badge warn" style="font-size: 10px; color: #f59e0b;">⚠️ ${t('icon_name_exists_overwrite')}</span>`;
      } else {
        statusEl.innerHTML = `<span class="badge ok" style="font-size: 10px; color: #10b981;">${t('icon_name_available')}</span>`;
      }
      return { exists, cleanName };
    };

    const analyzeIsDarkSilhouette = (ctx, w, h) => {
      try {
        const imgData = ctx.getImageData(0, 0, w, h);
        const data = imgData.data;
        let totalOpaque = 0;
        let lowSatCount = 0;
        let totalLuminance = 0;
        for (let i = 0; i < data.length; i += 4) {
          const a = data[i + 3];
          if (a > 30) {
            totalOpaque++;
            const r = data[i], g = data[i + 1], b = data[i + 2];
            const max = Math.max(r, g, b);
            const min = Math.min(r, g, b);
            const sat = max === 0 ? 0 : (max - min) / max;
            if (sat < 0.25) lowSatCount++;
            const lum = 0.299 * r + 0.587 * g + 0.114 * b;
            totalLuminance += lum;
          }
        }
        if (totalOpaque < 10) return false;
        const avgLum = totalLuminance / totalOpaque;
        const isMonochrome = (lowSatCount / totalOpaque) > 0.85;
        return isMonochrome && avgLum < 110;
      } catch (e) {
        return false;
      }
    };

    const renderCanvasAtSize = (canvas, img, sz, invert) => {
      canvas.width = sz;
      canvas.height = sz;
      const ctx = canvas.getContext('2d');
      ctx.clearRect(0, 0, sz, sz);
      ctx.imageSmoothingEnabled = true;
      ctx.imageSmoothingQuality = 'high';

      const nw = img.naturalWidth || img.width || sz;
      const nh = img.naturalHeight || img.height || sz;
      const scale = Math.min(sz / nw, sz / nh);
      const w = Math.max(1, Math.round(nw * scale));
      const h = Math.max(1, Math.round(nh * scale));
      const x = Math.round((sz - w) / 2);
      const y = Math.round((sz - h) / 2);
      ctx.drawImage(img, x, y, w, h);

      if (invert) {
        const imgData = ctx.getImageData(0, 0, sz, sz);
        const d = imgData.data;
        for (let i = 0; i < d.length; i += 4) {
          if (d[i + 3] > 15) {
            d[i] = 255;
            d[i + 1] = 255;
            d[i + 2] = 255;
          }
        }
        ctx.putImageData(imgData, 0, 0);
      }

      const dataUrl = canvas.toDataURL('image/png');
      const approxBytes = Math.round((dataUrl.length * 3) / 4);
      return { w, h, approxBytes };
    };

    const redrawCustomCanvas = () => {
      const canvas = document.getElementById('customIconCanvas');
      const invertCheck = document.getElementById('customIconInvertCheck');
      const previewSz = document.getElementById('customIconPreviewSize');
      if (!canvas || !rawIconImage) return;

      const invert = Boolean(invertCheck && invertCheck.checked);
      let res = renderCanvasAtSize(canvas, rawIconImage, 64, invert);
      if (res.approxBytes > 12288) {
        res = renderCanvasAtSize(canvas, rawIconImage, 48, invert);
      }
      if (res.approxBytes > 14336) {
        res = renderCanvasAtSize(canvas, rawIconImage, 40, invert);
      }

      if (previewSz) {
        const mode = invert ? t('icon_mode_white_silhouette') : t('icon_mode_original_colors');
        previewSz.textContent = tf('icon_preview_size', { width: res.w, height: res.h, bytes: res.approxBytes, mode: mode });
      }
    };

    const processImageToCanvas = (img, labelText) => {
      rawIconImage = img;
      const canvas = document.getElementById('customIconCanvas');
      const previewRow = document.getElementById('customIconPreviewRow');
      const previewLbl = document.getElementById('customIconPreviewLabel');
      const invertCheck = document.getElementById('customIconInvertCheck');
      const nameInput = document.getElementById('customIconNameInput');
      if (!canvas) return;
      renderCanvasAtSize(canvas, img, 64, false);
      const ctx = canvas.getContext('2d');

      // Auto-detect if image is dark monochrome silhouette
      const isDarkSil = analyzeIsDarkSilhouette(ctx, 64, 64);
      if (invertCheck) {
        invertCheck.checked = isDarkSil;
      }

      // Populate icon name input if empty or from labelText
      if (nameInput) {
        let suggestedName = (labelText || '')
          .replace(/\.[^/.]+$/, '')
          .replace(/^custom_/i, '')
          .replace(/[^a-zA-Z0-9_-]/g, '_')
          .toLowerCase();
        if (!suggestedName && this.iconPickerCurrentVal) {
          suggestedName = this.iconPickerCurrentVal.replace(/\.[^/.]+$/, '').replace(/^custom_/i, '');
        }
        nameInput.value = suggestedName || 'my_icon';
        checkCustomIconNameStatus();
      }

      if (previewRow) previewRow.style.display = 'flex';
      if (previewLbl) previewLbl.textContent = labelText || t('custom_icon_label');

      redrawCustomCanvas();
    };

    document.getElementById('customIconInvertCheck')?.addEventListener('change', () => {
      redrawCustomCanvas();
    });

    document.getElementById('customIconNameInput')?.addEventListener('input', () => {
      checkCustomIconNameStatus();
    });

    const loadImgFromBlob = (blob, label) => {
      const img = new Image();
      img.onload = () => {
        URL.revokeObjectURL(img.src);
        processImageToCanvas(img, label);
      };
      img.onerror = () => showToast(t("fail_decode_img"), 'error');
      img.src = URL.createObjectURL(blob);
    };

    const customFileInput = document.getElementById('customIconFileInput');
    customFileInput?.addEventListener('change', (e) => {
      const file = e.target.files && e.target.files[0];
      if (!file) return;
      loadImgFromBlob(file, file.name);
    });

    const btnFetchUrl = document.getElementById('btnFetchCustomIconUrl');
    btnFetchUrl?.addEventListener('click', async () => {
      const urlInput = document.getElementById('customIconUrlInput');
      const url = urlInput?.value.trim();
      if (!url) {
        showToast(t("enter_img_url"), 'warning');
        return;
      }
      btnFetchUrl.disabled = true;
      btnFetchUrl.textContent = t('fetching_ellipsis');
      try {
        let blob = null;
        try {
          const res = await fetch(url, { mode: 'cors' });
          if (res.ok) blob = await res.blob();
        } catch (corsErr) {
          console.log('Direct fetch CORS error, trying hub proxy...', corsErr);
        }
        if (!blob) {
          const proxyUrl = `${this.client.baseUrl}/api/custom-icons/proxy-fetch?url=${encodeURIComponent(url)}`;
          const pRes = await fetch(proxyUrl, { headers: this.client.getHeaders() }); /* login token */
          if (pRes.status === 401) {
            /* binary reply, so no client.request(); open the login prompt the same way */
            window.dispatchEvent(new CustomEvent('harmony:unauthorized'));
            throw new Error(t('auth_failed_check_credentials'));
          }
          if (!pRes.ok) throw new Error(tf('http_status_from_proxy', { status: pRes.status }));
          blob = await pRes.blob();
        }
        const fn = url.split('/').pop().split('?')[0] || 'remote_icon.png';
        loadImgFromBlob(blob, fn);
        showToast(t('image_loaded_resized'), 'success');
      } catch (err) {
        showToast(t("could_not_fetch_img") + err.message, 'error');
      } finally {
        btnFetchUrl.disabled = false;
        btnFetchUrl.textContent = t('btn_fetch');
      }
    });

    const btnSaveIcon = document.getElementById('btnSaveCustomIcon');
    btnSaveIcon?.addEventListener('click', async () => {
      const canvas = document.getElementById('customIconCanvas');
      if (!canvas) return;

      const { exists, cleanName } = checkCustomIconNameStatus();
      let iconName = cleanName;
      if (!iconName) {
        iconName = 'icon_' + Date.now();
      }

      if (exists) {
        const ok = await showConfirm(tf("icon_already_exists", { name: iconName }), { title: t('confirm_title'), okText: t('replace') });
        if (!ok) return;
      }

      // Ensure canvas has latest pixel rendering (with silhouette or original colors)
      redrawCustomCanvas();
      const dataUrl = canvas.toDataURL('image/png');

      btnSaveIcon.disabled = true;
      btnSaveIcon.textContent = t('uploading_ellipsis');
      try {
        let type = 'custom';
        let id = iconName;
        if (this.currentIconPickerTarget === 'actEditIcon') {
          type = 'activity';
          id = document.getElementById('actEditId')?.value || iconName;
        } else if (this.currentIconPickerTarget === 'editDevIcon') {
          type = 'device';
          id = this.selectedIrDeviceId || this.currentIrDeviceId || iconName;
        }

        const uploadRes = await this.client.uploadCustomIcon(type, id, dataUrl, iconName);
        const iconFn = uploadRes.filename || `custom_${iconName}.png`;
        showToast(tf('custom_icon_saved_queued', { name: iconName }), 'success');

        if (typeof this.iconPickerCallback === 'function') {
          await this.iconPickerCallback(iconFn);
        } else if (this.currentIconPickerTarget) {
          const targetSel = document.getElementById(this.currentIconPickerTarget);
          if (targetSel) {
            let opt = Array.from(targetSel.options).find(o => o.value === iconFn);
            if (!opt) {
              opt = document.createElement('option');
              opt.value = iconFn;
              opt.textContent = this.formatIconDisplayName(iconFn);
              targetSel.appendChild(opt);
            }
            targetSel.value = iconFn;
            targetSel.dispatchEvent(new Event('change'));
            this.updateBadgeForSelect(targetSel, this.currentIconPickerBadge);
          }
        }

        const prevRow = document.getElementById('customIconPreviewRow');
        if (prevRow) prevRow.style.display = 'none';
        const urlInp = document.getElementById('customIconUrlInput');
        if (urlInp) urlInp.value = '';
        if (customFileInput) customFileInput.value = '';
        rawIconImage = null;

        await this.loadAvailableIcons(true);
        this.renderIconPickerGrid(document.getElementById('iconPickerSearch')?.value || '');
      } catch (err) {
        showToast(t("fail_upload_icon") + err.message, 'error');
      } finally {
        btnSaveIcon.disabled = false;
        btnSaveIcon.textContent = t('upload_push_remote');
      }
    });

    // Bluetooth Auto-Detect Delay
    document.getElementById('btnAutoDetectBtDelay')?.addEventListener('click', () => {
      const devId = this.selectedIrDeviceId || this.currentIrDeviceId;
      if (devId) this.openBtDelayCalibrator(devId);
      else showToast(t("select_device_first"), 'warning');
    });

    const btCalibModal = document.getElementById('btDelayCalibrateModal');
    const closeBtCalib = () => {
      if (btCalibModal) btCalibModal.style.display = 'none';
      if (this._btCalibrateInterval) clearInterval(this._btCalibrateInterval);
      if (this._btCalibratePoll) clearInterval(this._btCalibratePoll);
      const startBtn = document.getElementById('btnBtCalibrateStart');
      if (startBtn) {
        startBtn.disabled = false;
        startBtn.textContent = t('start_detection_test');
      }
      document.getElementById('btCalibrateTimer')?.classList.remove('bt-timer-active');
    };
    document.getElementById('btnBtCalibrateClose')?.addEventListener('click', closeBtCalib);
    document.getElementById('btnBtCalibrateCancel')?.addEventListener('click', closeBtCalib);

    document.getElementById('btnBtCalibrateStart')?.addEventListener('click', () => {
      const devId = document.getElementById('btCalibrateDevId')?.value;
      if (devId) this.startBtDelayCalibration(devId);
    });

    document.getElementById('btnBtCalibratePowerOff')?.addEventListener('click', async () => {
      const devId = document.getElementById('btCalibrateDevId')?.value;
      if (!devId) return;
      const trigVal = document.getElementById('btCalibratePowerCmd')?.value;
      let offDevId = devId;
      if (trigVal && trigVal.includes(':')) {
        offDevId = trigVal.split(':')[0];
      }
      const offDev = (this.inventory?.devices || []).find(d => String(d.id) === String(offDevId));
      const cmds = (this.deviceCommandsMap && this.deviceCommandsMap[offDevId]) || offDev?.commands || [];
      const offCmd = cmds.find(c => /poweroff|powertoggle|power|off|sleep|standby/i.test(typeof c === 'string' ? c : (c.name || '')));
      if (offCmd) {
        const offCmdName = typeof offCmd === 'string' ? offCmd : offCmd.name;
        const devName = offDev?.name || t('device_generic');
        showToast(tf('sending_cmd_to_dev', { cmd: offCmdName, dev: devName }), 'info', 2000);
        try {
          await this.client.sendCommand(offDevId, offCmdName);
          const stateEl = document.getElementById('btCalibrateStateMsg');
          if (stateEl) stateEl.textContent = tf('poweroff_cmd_sent_to', { cmd: offCmdName, device: devName });
        } catch (e) {
          showToast(t("error_sending_cmd") + (e.message || e), 'error');
        }
      } else {
        showToast(t('no_poweroff_cmd_found'), 'info', 3000);
      }
    });

    document.getElementById('btnBtCalibrateApply')?.addEventListener('click', () => this.applyCalibratedBtDelay());
  }

  bindEvents() {
    if (this._eventsBound) return;
    this._eventsBound = true;
    this.bindNavigationAndDeviceEvents();
    this.bindIrAndSettingsEvents();
  }
}
