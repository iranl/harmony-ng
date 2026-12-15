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
import { HarmonyAppEventsActions } from './app_events_actions.js';

/* pages drawn from the inventory or the activities (see redrawDataView) */
const DATA_VIEWS = new Set(['overview', 'activity-remote', 'activities', 'control', 'ir', 'bluetooth', 'bt-keyboard']);

export class HarmonyAppActivitiesState extends HarmonyAppEventsActions {
  async refreshDiskSpace() {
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
  }

  async checkHealthAndVersion() {
    try {
      const health = await this.client.getHealth();
      if (health && health.min_app_version) {
        if (this.isNative && this.isVersionOlder(APP_VERSION, health.min_app_version)) {
          this.showOutdatedAppModal(health.min_app_version, APP_VERSION);
        }
      }
    } catch (err) {
      console.warn('Health check note:', err);
    }
    // A slow Internet connection must not delay the local remote. Native
    // profiles can change Hubs, so keep their version lookup serialized.
    if (this.isNative) await this.checkOnlineVersions();
    else this.checkOnlineVersions().then(() => {
      if (!this.loadingHub && (this.onlineVersion || this.onlineNextMajor)) this.checkBanners();
    }).catch(err => console.warn('Update check failed', err));
  }

  isVersionOlder(appVer, minVer) {
    const parse = (v) => String(v).replace(/^v/, '').split('.').map(n => parseInt(n, 10) || 0);
    const a = parse(appVer);
    const m = parse(minVer);
    for (let i = 0; i < Math.max(a.length, m.length); i++) {
      const av = a[i] || 0;
      const mv = m[i] || 0;
      if (av < mv) return true;
      if (av > mv) return false;
    }
    return false;
  }

  showOutdatedAppModal(minVer, curVer) {
    let modal = document.getElementById('outdatedAppModal');
    if (!modal) {
      modal = document.createElement('div');
      modal.id = 'outdatedAppModal';
      modal.style.cssText = 'position:fixed;top:0;left:0;width:100%;height:100%;background:rgba(0,0,0,0.85);z-index:9999;display:flex;align-items:center;justify-content:center;padding:20px;';
      modal.innerHTML = `
        <div class="card" style="max-width:420px;text-align:center;border-color:var(--danger);box-shadow:0 8px 32px rgba(239,68,68,0.3);">
          <div style="font-size:36px;margin-bottom:8px;">⚠️</div>
          <h3 style="color:var(--danger);margin-bottom:8px;" data-i18n="app_outdated">${t('app_outdated')}</h3>
          <p style="font-size:14px;color:var(--text-bright);margin-bottom:12px;" data-i18n="app_outdated_msg">${t('app_outdated_msg')}</p>
          <div class="muted mini" style="margin-bottom:16px;">
            ${t('current_colon', 'Current:')} <strong>v${escapeHtml(curVer)}</strong> • ${t('required_colon', 'Required:')} <strong>v${escapeHtml(minVer)}+</strong>
          </div>
          <div style="display:flex;gap:8px;justify-content:center;flex-wrap:wrap;">
            <button type="button" class="btn btn-primary" onclick="window.location.reload(true)">${t('btn_reload', 'Reload')}</button>
            <button type="button" class="btn btn-secondary" onclick="if(window.caches){caches.keys().then(k=>Promise.all(k.map(n=>caches.delete(n)))).finally(()=>location.reload(true))}else{location.reload(true)}">${t('btn_clear_cache', 'Clear Cache')}</button>
            <button type="button" class="btn btn-secondary" onclick="document.getElementById('outdatedAppModal').remove()">${t('btn_continue_anyway', 'Continue Anyway')}</button>
          </div>
        </div>
      `;
      document.body.appendChild(modal);
    }
  }

  async loadActiveHub() {
    if (!this.isNative) {
      const isBrowser = (typeof window !== 'undefined' && window.location && window.location.hostname);
      const host = isBrowser ? window.location.hostname : '127.0.0.1';
      const port = (isBrowser && window.location.port) ? parseInt(window.location.port, 10) : 8089;
      this.activeHub = {
        id: 'local_hub',
        name: 'Harmony Hub',
        host: host,
        port: port,
        wsPort: port
      };
    } else {
      let saved = await getActiveHub();
      if (!saved) {
        const hubs = await getSavedHubs();
        if (hubs && hubs.length > 0) saved = hubs[0];
      }

      if (saved && saved.host && saved.host !== 'localhost' && saved.host !== '127.0.0.1') {
        this.activeHub = saved;
      } else {
        // Do NOT create a default device for localhost
        this.activeHub = null;
      }
    }

    const lbl = document.getElementById('activeHubLabel');
    const ovLbl = document.getElementById('ovActiveHubLabel');

    const banner = document.getElementById('activityBanner');
    if (this.isNative && banner) banner.style.display = this.activeHub?.host ? '' : 'none';
    if (!this.activeHub || !this.activeHub.host) {
      if (lbl) lbl.textContent = t('no_hub_short');
      if (ovLbl) ovLbl.textContent = t('active_none');
      this.loadingHub = false;
      this.client.updateHub(null);
      setStockIconBaseUrl('');
      this.setHubStatus(false);
      this.activitiesData = { activities: [], currentId: '-1', currentName: t('no_hub_short'), isOffline: true };
      this.activitiesRead = false;
      this.inventory = { devices: [] };
      this.updateActivityBanner();
      if (this.isNative) {
        setTimeout(() => this.scanNetwork(true), 400);
      }
      return;
    }

    if (lbl) lbl.textContent = this.activeHub.name || 'Harmony Hub';
    if (ovLbl) ovLbl.textContent = tf('active_name', { name: this.activeHub.name || this.activeHub.host });
    // The first WebSocket connection can arrive while the initial inventory
    // is loading. Let switchTab render it once, after role checks have run.
    this.loadingHub = true;
    try {
      this.client.updateHub(this.activeHub);
      setStockIconBaseUrl(this.client.baseUrl);
      await this.checkHealthAndVersion();
      await this.refreshData();
    } finally {
      this.loadingHub = false;
    }
    this.switchTab(this.currentTab, false);
    this.startHealthMonitoring();
  }

  async refreshData() {
    try {
      const status = this.client.getStatus().catch(() => null);
      const [inv, acts, stat, plugins] = await Promise.all([
        this.client.getInventory(),
        this.client.getActivities({}, status),
        status,
        (this.client.getPlugins ? this.client.getPlugins().catch(() => null) : Promise.resolve(null))
      ]);
      this.inventory = inv || { devices: [] };
      this.activitiesData = acts || { activities: [], currentId: '-1', currentName: 'PowerOff' };
      this.activitiesRead = Boolean(acts);
      if (plugins) {
        this._pluginsFetched = true;
        this.installedPlugins = Array.isArray(plugins) ? plugins : (plugins?.plugins || []);
        if (typeof this.updateDeviceStudioPluginTypes === 'function') {
          this.updateDeviceStudioPluginTypes();
        }
      }

      const hasIcons = Boolean(stat?.has_icons || getCachedIconsCount() > 0);
      const wasAvailable = stockIconsAvailable;
      setStockIconsAvailable(hasIcons);
      if (hasIcons && (!this.availableIcons || this.availableIcons.length === 0)) {
        this.loadAvailableIcons();
      }
      if (!this.loadingHub && !wasAvailable && hasIcons) {
        if (this.currentTab === 'activity-remote') this.renderActivityRemote();
        else if (this.currentTab === 'control') this.renderControlView();
      }
      this.updateIconCacheUI();

      if (stat) {
        if (stat.role) this.userRole = stat.role;
        if (stat.user) {
          // the app's token reports itself as "pat:<token name>": show the account it belongs to
          const appUser = String(stat.user).startsWith('pat:') && this.client?.hub?.username;
          this.currentUser = appUser || stat.user;
        }
        if (typeof stat.auth_enabled !== 'undefined') this.authEnabled = Boolean(stat.auth_enabled);
        this.applyRoleRestrictions();
        if (stat.hub_name) {
          const lbl = document.getElementById('activeHubLabel');
          if (lbl) lbl.textContent = stat.hub_name;
          const ovLbl = document.getElementById('ovActiveHubLabel');
          if (ovLbl) ovLbl.textContent = tf('active_name', { name: stat.hub_name });
          if (this.activeHub) this.activeHub.name = stat.hub_name;
        }
      }

      // Populate deviceCommandsMap and sort commands alphabetically
      this.deviceCommandsMap = {};
      (this.inventory.devices || []).forEach(d => {
        if (d && d.id) {
          const cmds = Array.isArray(d.commands) ? [...d.commands] : [];
          cmds.sort((a, b) => {
            const na = (typeof a === 'string' ? a : (a.name || a.label || '')).toLowerCase();
            const nb = (typeof b === 'string' ? b : (b.name || b.label || '')).toLowerCase();
            return na.localeCompare(nb);
          });
          this.deviceCommandsMap[d.id] = cmds;
          d.commands = cmds;
        }
      });

      this.recordSuccess();
    } catch (err) {
      console.warn('Failed to load hub data:', err);
      const isAuthErr = err?.status === 401 || (err?.message && (err.message.includes('Authentication') || err.message.includes('401')));
      this.recordFailure(err);
      this.activitiesData = { activities: [], currentId: '-1', currentName: isAuthErr ? t('sign_in_required') : t('offline'), isOffline: !isAuthErr };
      this.activitiesRead = false;
      this.inventory = { devices: [] };
    }
    this.updateActivityBanner();
    this.checkBanners();
    if (!this.loadingHub) this.redrawDataView();
  }

  /* After a language change. Pages drawn from the inventory or the activities are drawn again
   * (waiting while a field is being typed in, as for a data change), keeping the values shown in
   * their selects and fields (redrawKeepingChoices). The settings forms and the
   * remote editors are never reloaded: that would drop a typed value or an unsaved key map. Only
   * their status parts are drawn again (MQTT badge, network and Wi-Fi / Ethernet state, RF status,
   * services, system info); the rest follows when the page is opened again. */
  redrawForLanguage() {
    const tab = this.currentTab;
    if (DATA_VIEWS.has(tab)) {
      if (this.isEditingIn(`view-${tab}`)) this.redrawDataView();
      else return this.redrawKeepingChoices(tab);
    } else if (tab === 'rf-remote') this.refreshRfStatus();
    else if (tab === 'mqtt') this.refreshMqttStatus();
    else if (tab === 'network') this.refreshNetworkStatus();
    else if (tab === 'system') { this.refreshServiceStatuses(); this.refreshSystemInfo(); }
  }

  /* A language change does not change the data, so the page is drawn again with the choices
   * shown before: a select or field the user changed but did not save yet (blaster port, BT
   * keyboard device or host) keeps its value instead of going back to the saved one. */
  async redrawKeepingChoices(tab) {
    const view = document.getElementById(`view-${tab}`);
    const kept = [];
    if (view) {
      view.querySelectorAll('select, input, textarea').forEach((el) => {
        const input = String(el.tagName).toUpperCase() === 'INPUT';
        if (!el.id || (input && /^(file|button|submit|reset)$/i.test(el.type || ''))) return;
        const box = input && /^(checkbox|radio)$/i.test(el.type || '');
        kept.push({ id: el.id, box, value: box ? el.checked : el.value });
      });
    }
    try {
      await this.renderTab(tab);
    } catch (err) {
      console.warn('Redraw after a language change failed:', err);
      return;
    }
    for (const k of kept) {
      const el = document.getElementById(k.id);
      if (!el) continue;
      if (k.box) { el.checked = k.value; continue; }
      if (el.value === k.value) continue;
      if (String(el.tagName).toUpperCase() === 'SELECT' && !Array.from(el.options || []).some(o => o.value === k.value)) continue;
      el.value = k.value;
    }
  }

  /* Every save and every live config_changed push ends in refreshData(): redraw the open page
   * when it is drawn from the inventory or the activities, so a change shows without a reload.
   * Left alone: pages with their own settings forms (network, mqtt, backup, system, hubs) and
   * the remote editors, which keep unsaved edits outside form fields (rf-remote, remotes). */
  redrawDataView() {
    const tab = this.currentTab;
    if (!DATA_VIEWS.has(tab)) return;
    if (this.isEditingIn(`view-${tab}`)) {
      this.redrawWhenEditingEnds(tab);
      return;
    }
    this.renderTab(tab);
  }

  /* A redraw would reset the field being typed in: wait until focus leaves the page's fields */
  redrawWhenEditingEnds(tab) {
    if (this.pendingRedrawTab) return;
    this.pendingRedrawTab = tab;
    const onFocusOut = () => setTimeout(() => {
      if (this.currentTab === tab && this.isEditingIn(`view-${tab}`)) return;
      document.removeEventListener('focusout', onFocusOut);
      this.pendingRedrawTab = null;
      if (this.currentTab === tab) this.renderTab(tab);
    }, 0);
    document.addEventListener('focusout', onFocusOut);
  }

  async refreshActivityState() {
    try {
      const acts = await this.client.getActivities();
      if (acts) {
        this.activitiesData = acts;
        this.activitiesRead = true;
        this.recordSuccess();
        this.updateActivityBanner();
        /* the sleep timer's state once (again after a failed read), then the sleep_timer events
         * keep it; a WebSocket reconnect reads it again (app_core.js) */
        if (!this.sleepTimer && !this.sleepTimerUnsupported) this.loadSleepTimer();
      }
    } catch (err) {
      this.recordFailure(err);
    }
  }

  switchTab(tabId, pushHistory = true) {
    if (this.userRole === 'user' && !['activities', 'control', 'activity-remote', 'hubs'].includes(tabId)) {
      tabId = 'activities';
    }
    if (!tabId || (tabId === 'hubs' && !this.isNative)) tabId = 'overview';
    this.currentTab = tabId;
    const banner = document.getElementById('activityBanner');
    const launcher = tabId === 'activity-remote';
    if (banner && banner.classList.contains('on-launcher') !== launcher) {
      banner.classList.toggle('on-launcher', launcher);
      this.updateActivityBanner();
    }
    if (pushHistory && typeof window !== 'undefined' && window.history) {
      if (window.location.hash !== `#${tabId}`) {
        window.history.pushState({ tab: tabId }, '', `#${tabId}`);
      }
    }

    // Toggle active view panel
    document.querySelectorAll('.view-panel').forEach(panel => {
      panel.classList.toggle('active', panel.id === `view-${tabId}`);
    });

    // Update top nav tabs active state
    document.querySelectorAll('.nav-tab-btn').forEach(btn => {
      const t = btn.getAttribute('data-tab');
      btn.classList.toggle('active', t === tabId);
    });

    // Update bottom nav active state
    document.querySelectorAll('.app-nav .nav-item').forEach(btn => {
      const t = btn.getAttribute('data-tab');
      btn.classList.toggle('active', t === tabId);
    });

    // Update drawer item active state
    document.querySelectorAll('.drawer-item').forEach(btn => {
      const t = btn.getAttribute('data-view-target');
      btn.classList.toggle('active', t === tabId);
    });

    this.renderTab(tabId);
  }

  /* Returns the view loader's promise when it has one, so a caller can wait for the page */
  renderTab(tabId) {
    if (tabId === 'overview') return this.loadDashboard();
    else if (tabId === 'activity-remote') return this.renderActivityRemote();
    else if (tabId === 'activities') return this.loadActivitiesView();
    else if (tabId === 'control') this.renderControlView();
    else if (tabId === 'ir') this.renderIrView();
    else if (tabId === 'lab') this.initLabView();
    else if (tabId === 'bluetooth') return this.loadBtView();
    else if (tabId === 'bt-keyboard') return this.loadBtKeyboardView();
    else if (tabId === 'rf-remote') { this.loadRemoteView(); this.refreshRfStatus(); }
    else if (tabId === 'remotes') this.loadRemotesView();
    else if (tabId === 'mqtt') this.loadMqttView();
    else if (tabId === 'network') this.loadNetworkView();
    else if (tabId === 'backup') this.loadBackupView();
    else if (tabId === 'system') this.loadSystemView();
    else if (tabId === 'plugins') this.loadPluginsView();
    else if (tabId === 'hubs') this.renderHubsList();
  }

  async startActivity(id) {
    const actId = String(id);
    await this.remoteEngine.triggerHaptic();
    const acts = this.activitiesData?.activities || [];
    const aObj = acts.find(x => String(x.id) === actId);
    const actName = aObj ? (aObj.name || aObj.label) : actId;

    this.activitiesData.isTransitioning = true;
    this.activitiesData.transitionTarget = actId;
    this.activitiesData.transitionStep = 1;
    this.activitiesData.transitionTotal = 4;
    this.activitiesData.transitionDesc = tf('starting_activity_name', { name: actName });
    this.updateActivityBanner();

    try {
      const res = await this.client.startActivity(actId);
      if (res && res.error && !res.ok) {
        alert(res.error);
        this.activitiesData.isTransitioning = false;
        this.updateActivityBanner();
        return;
      }
      this.pollActivityTransition(actId);
    } catch (err) {
      alert(t('failed_start_act', 'Failed to start activity: ') + (err.message || err));
      this.activitiesData.isTransitioning = false;
      this.updateActivityBanner();
    }
  }

  async stopActivity() {
    await this.remoteEngine.triggerHaptic();
    this.activitiesData.isTransitioning = true;
    this.activitiesData.transitionTarget = '-1';
    this.activitiesData.transitionStep = 1;
    this.activitiesData.transitionTotal = 3;
    this.activitiesData.transitionDesc = t('powering_off_devices');
    this.updateActivityBanner();

    try {
      const res = await this.client.stopActivity();
      if (res && res.error && !res.ok) {
        alert(res.error);
        this.activitiesData.isTransitioning = false;
        this.updateActivityBanner();
        return;
      }
      this.pollActivityTransition('-1');
    } catch (err) {
      alert(t('failed_stop_act', 'Failed to stop activity: ') + (err.message || err));
      this.activitiesData.isTransitioning = false;
      this.updateActivityBanner();
    }
  }

  pollActivityTransition(targetId, attempts = 35) {
    if (this.actPollTimer) {
      clearTimeout(this.actPollTimer);
      this.actPollTimer = null;
    }
    const check = async () => {
      await this.refreshActivityState();
      this.updateActivityBanner();
      if (this.currentTab === 'activity-remote') {
        this.renderActivityRemote();
      }
      const isTrans = Boolean(this.activitiesData && this.activitiesData.isTransitioning);
      const cur = String((this.activitiesData && this.activitiesData.currentId) ?? '-1');
      const targetMatches = (targetId === null || targetId === undefined || cur === String(targetId));

      if (attempts > 0 && (isTrans || !targetMatches)) {
        attempts--;
        this.actPollTimer = setTimeout(check, 600);
      } else {
        this.actPollTimer = null;
        this.wsProgress = null;
        if (this.activitiesData) {
          this.activitiesData.isTransitioning = false;
        }
        this.updateActivityBanner();
        if (this.currentTab === 'activity-remote') {
          this.renderActivityRemote();
        }
      }
    };
    check();
  }

  /* Activity sleep timer (issue #338), next to Power Off: a list of durations while an activity
   * runs; while a timer runs, its first entry shows the time left. The state comes from
   * GET /api/sleep-timer and the sleep_timer WebSocket event. */
  setSleepTimerState(st) {
    if (!st || typeof st !== 'object') return;
    this.sleepTimer = {
      active: Boolean(st.active),
      minutes: st.minutes ?? null,
      remainingS: Number(st.remainingS) || 0,
      at: Date.now(),
    };
    this.updateSleepTimerControl();
  }

  sleepTimerLeftMinutes() {
    const st = this.sleepTimer;
    if (!st?.active) return 0;
    const left = st.remainingS - (Date.now() - st.at) / 1000;
    return Math.max(1, Math.ceil(left / 60));
  }

  async loadSleepTimer() {
    if (!this.client || typeof this.client.getSleepTimer !== 'function') return;
    try {
      this.setSleepTimerState(await this.client.getSleepTimer());
    } catch (err) {
      this.sleepTimer = null;
      /* Only a Hub without the route hides the control for good: 404, or 403/405 from an older
       * Hub that rejects the unknown route for the user role before routing it. Any other
       * failure (network, timeout, 5xx, sign-in) leaves it, and the next activity refresh asks
       * again */
      if ([403, 404, 405].includes(err?.status)) this.sleepTimerUnsupported = true;
      this.updateSleepTimerControl();
    }
  }

  updateSleepTimerControl(isOff, isTransitioning) {
    const sel = document.getElementById('bannerSleepTimer');
    if (!sel) return;
    if (isOff === undefined) {
      const curId = String(this.activitiesData?.currentId || '-1');
      isOff = curId === '-1' || curId === '0';
      isTransitioning = Boolean(this.activitiesData?.isTransitioning || this.wsProgress);
    }
    const show = !isOff && !this.sleepTimerUnsupported;
    sel.style.display = show ? '' : 'none';
    if (!show) {
      clearInterval(this.sleepTimerTick);
      this.sleepTimerTick = null;
      return;
    }
    const active = Boolean(this.sleepTimer?.active);
    const head = active
      ? tf('sleep_timer_left', { n: this.sleepTimerLeftMinutes() })
      : t('map_action_sleep_timer');
    const durations = [15, 30, 45, 60, 90, 120, 180, 240];
    const label = m => (m >= 60 && m % 60 === 0 ? tf('sleep_timer_hours_opt', { n: m / 60 }) : tf('sleep_timer_minutes_opt', { n: m }));
    /* The list is rebuilt only when what it shows changed, and never while it is open (focused):
     * activity and timer events arrive at any time and a rebuild would close it under the
     * user's finger. A change that waited is drawn when the list loses focus. */
    const key = `${active ? 1 : 0}|${head}`;
    if (document.activeElement === sel) {
      sel.dataset.stale = sel.dataset.key === key ? '' : '1';
    } else if (sel.dataset.key !== key) {
      sel.innerHTML = `<option value="" selected>${escapeHtml(head)}</option>` +
        (active ? `<option value="0">${escapeHtml(t('sleep_timer_cancel_opt'))}</option>` : '') +
        durations.map(m => `<option value="${m}">${escapeHtml(label(m))}</option>`).join('');
      sel.dataset.key = key;
      sel.dataset.stale = '';
      sel.value = '';
    }
    sel.disabled = Boolean(isTransitioning);
    sel.classList.toggle('active', active);
    if (!sel.dataset.bound) {
      sel.dataset.bound = '1';
      sel.addEventListener('blur', () => {
        if (sel.dataset.stale) this.updateSleepTimerControl();
      });
      sel.addEventListener('change', async () => {
        const v = sel.value;
        if (v === '') return;
        sel.dataset.key = ''; /* drawn again after the pick, whatever the answer */
        /* A native select keeps focus after a pick: let it go, so the answer is drawn at once
         * (not deferred as for an open list) and the same entry can be picked again */
        sel.value = '';
        sel.blur();
        try {
          this.setSleepTimerState(await this.client.setSleepTimer(Number(v)));
        } catch (err) {
          showToast(tf('sleep_timer_failed', { error: err?.message || '' }), 'error');
          this.updateSleepTimerControl();
        }
      });
    }
    /* the time left goes down by itself between events */
    clearInterval(this.sleepTimerTick);
    this.sleepTimerTick = active ? setInterval(() => {
      const first = sel.options[0];
      if (first && this.sleepTimer?.active) first.textContent = tf('sleep_timer_left', { n: this.sleepTimerLeftMinutes() });
    }, 30000) : null;
  }

  updateActivityBanner() {
    const listEl = document.getElementById('bannerActivitiesList');
    if (!listEl) return;

    // Filter out extraneous Power Off activity (id = -1 or named PowerOff)
    const acts = (this.activitiesData.activities || []).filter(a => {
      const idStr = String(a.id || '');
      const nameStr = (a.name || a.label || '').toLowerCase().replace(/[\s_-]/g, '');
      return idStr !== '-1' && idStr !== '-1.0' && a.id !== -1 && nameStr !== 'poweroff';
    });
    const curId = String(this.activitiesData.currentId || '-1');
    const curName = (this.activitiesData.currentName || '').toLowerCase().replace(/[\s_-]/g, '');
    const isOff = curId === '-1' || curId === '0' || !curId || curName === 'poweroff';
    const isTransitioning = Boolean(this.activitiesData.isTransitioning || this.wsProgress);

    this.updateSleepTimerControl(isOff, isTransitioning);
    const banner = document.getElementById('activityBanner');
    banner?.classList.toggle('standby', isOff && !isTransitioning);
    banner?.classList.toggle('switching', isTransitioning);
    document.querySelectorAll('.btn-start-act-idle').forEach(btn => { btn.disabled = isTransitioning; });

    const pwrBtn = document.getElementById('btnBannerPowerOff');
    if (pwrBtn) {
      pwrBtn.classList.toggle('active', isOff);
      pwrBtn.classList.remove('btn-primary');
      pwrBtn.classList.add('btn-danger');
      pwrBtn.title = isOff ? t('hub_currently_powered_off') : t('power_off_all_devices');
      pwrBtn.disabled = isTransitioning;
      if (isTransitioning) pwrBtn.style.opacity = '0.5';
      else if (isOff) pwrBtn.style.opacity = '0.75';
      else pwrBtn.style.opacity = '';
    }

    // Update Transition Progress Card
    const transCard = document.getElementById('bannerTransitionCard');
    const transName = document.getElementById('bannerTransitionName');
    const transDesc = document.getElementById('bannerTransitionDesc');
    const transBar = document.getElementById('bannerTransitionProgress');

    if (transCard) {
      if (isTransitioning) {
        transCard.style.display = 'block';
        const targetId = String(this.wsProgress?.activityId || this.wsProgress?.activity || this.activitiesData?.transitionTarget || '');
        const targetAct = acts.find(a => String(a.id) === targetId);
        let titleText = t('switching_activity');
        if (targetId === '-1' || targetId === '0') {
          titleText = t('powering_off_ellipsis');
        } else if (targetAct) {
          titleText = tf('starting_activity_name', { name: targetAct.name || targetAct.label });
        }

        const step = this.wsProgress?.currentStep ?? this.wsProgress?.step ?? this.activitiesData?.transitionStep ?? 0;
        const total = this.wsProgress?.totalSteps ?? this.wsProgress?.total ?? this.activitiesData?.transitionTotal ?? 0;
        const descText = this.wsProgress?.stepDesc || this.wsProgress?.desc || this.activitiesData?.transitionDesc || (step > 0 ? tf('step_of_total', { step: step, total: total }) : t('please_wait'));
        const pct = total > 0 ? Math.min(100, Math.max(10, Math.round((step / total) * 100))) : 40;

        if (transName) transName.textContent = titleText;
        if (transDesc) transDesc.textContent = descText;
        if (transBar) transBar.style.width = `${pct}%`;
      } else {
        transCard.style.display = 'none';
      }
    }

    // On the idle launcher the tiles already provide these actions. Avoid
    // building another row of hidden buttons and fetching their icons.
    if (isOff && !isTransitioning && banner?.classList.contains('on-launcher')) {
      listEl.textContent = '';
      return;
    }
    listEl.innerHTML = acts.map(a => {
      const isActive = !isOff && String(a.id) === curId;
      const isTarget = isTransitioning && String(a.id) === String(this.activitiesData?.transitionTarget);
      return `<button type="button" class="btn btn-xs ${isActive ? 'btn-primary' : 'btn-secondary'} banner-activity-btn ${isActive ? 'active' : ''} ${isTarget ? 'btn-switching' : ''}" data-act-id="${escapeHtml(a.id)}" ${isTransitioning ? 'disabled style="opacity:0.6;"' : ''}>${getActivityIconSvg(a.icon, a.type, 13)}${escapeHtml(a.name || a.label)}</button>`;
    }).join('');

    listEl.querySelectorAll('.banner-activity-btn').forEach(btn => {
      btn.addEventListener('click', async () => {
        const id = btn.getAttribute('data-act-id');
        if (!isOff && id === curId) return;
        await this.startActivity(id);
      });
    });
  }

  /* -------------------------------------------------------------
   * 1. Activity Remote View
   * ------------------------------------------------------------- */
}
