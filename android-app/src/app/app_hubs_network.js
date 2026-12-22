import { parseHubAddress } from '../hub_address.js';
import { HarmonyClient } from '../api.js';
import { setOtaSource, otaSource, officialSource, isOfficialSource } from '../update_source.js';
import { devInvolved, noWayBackText } from '../dev_builds.js';
import { getSavedHubs, saveHub, deleteHub, getActiveHub, setActiveHubId } from '../storage.js';
import { createAppToken, revokeAppToken, hubBaseUrl, loginFields, withLoginCheck, finishReplace } from '../app_token.js';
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
import { HarmonyAppAuthUsers } from './app_auth_users.js';

export class HarmonyAppHubsNetwork extends HarmonyAppAuthUsers {
  async showSoftwareVersions() {
    const log = document.getElementById('updateLog');
    try {
      if (log) log.textContent = t('fetching_system_update_status');
      const [sys, stat, rfStat] = await Promise.all([
        this.client.getSystemInfo().catch(() => ({})),
        this.client.getUpdateStatus().catch(() => ({})),
        this.client.getRfStatus().catch(() => ({}))
      ]);

      const online = await this.fetchOnlineHubVersion();
      let remoteVer = online ? `v${online}` : '';

      if (!remoteVer && stat.remote_version) {
        const clean = stat.remote_version.replace(/^v/, '').trim();
        if (clean !== '1.14.0' || (sys.version && sys.version.startsWith('1.'))) {
          remoteVer = stat.remote_version.startsWith('v') ? stat.remote_version : `v${stat.remote_version}`;
        }
      }

      const localVer = stat.local_version || ('v' + (sys.version || APP_VERSION));
      const targetRemote = remoteVer || '';
      // a development channel or build: the Hub's answer (dev_builds.js)
      const hasUpdate = devInvolved(stat) ? Boolean(stat.update_available)
        : Boolean(targetRemote && localVer && this.isVersionOlder(localVer, targetRemote));
      const kernelState = this.kernelRetryState(stat);

      let remotesInfo = '';
      if (rfStat?.slots && Array.isArray(rfStat.slots)) {
        for (const s of rfStat.slots) {
          if (s.active && s.sw_version && s.sw_version !== 'unknown' && s.sw_version !== 'N/A') {
            remotesInfo += tf('ver_remote_slot', { slot: s.slot, model: s.model || t('unknown_lc'), version: s.sw_version }) + '\n';
          }
        }
      }

      if (log) {
        log.textContent = tf('ver_hub_firmware', { value: sys.firmware || stat.fw_version || t('unknown_lc') }) + '\n' +
          tf('ver_hub_webui', { value: this.appVersion || APP_VERSION }) + '\n' +
          tf('ver_hub_daemon', { value: sys.version || stat.current_version || APP_VERSION }) + '\n' +
          tf('ver_commit', { value: stat.commit || sys.commit || 'dev' }) + '\n' +
          tf('ver_build', { value: stat.build_time || sys.build_time || 'Release' }) + '\n' +
          remotesInfo +
          tf('ver_local_hub', { value: localVer }) + '\n' +
          tf('ver_online', { value: remoteVer || t('unknown_lc') }) + '\n' +
          tf('ver_status', {
            value: kernelState ? `⚠️ ${t(kernelState === 'incomplete' ? 'hub_kernel_incomplete_desc' : 'hub_kernel_retry_desc')}`
              : hasUpdate ? `⚠️ ${t('update_available_short')}`
              : noWayBackText(stat, tf) ? `⚠️ ${noWayBackText(stat, tf)}` : `✓ ${t('up_to_date')}`
          });
      }
    } catch (err) {
      if (log) log.textContent = tf('version_info_failed', { error: err.message });
    }
  }

  /* The repo argument of an update request: '' for an official source (the Hub picks its own
     branch: ota4 or ota4-time64 by its platform), the field's value for a mirror */
  explicitRepo(value) {
    const clean = (value || '').trim().replace(/\/+$/, '').replace(/\/bin\/mips$/, '').replace(/\/+$/, '');
    return isOfficialSource(clean) ? '' : clean;
  }

  /* The update source field is the Hub's update_repo setting: the default URL is stored as
     empty, so the Hub follows the official source if it moves. */
  async saveUpdateRepo(value) {
    const clean = (value || '').trim().replace(/\/+$/, '').replace(/\/bin\/mips$/, '').replace(/\/+$/, '');
    const stored = isOfficialSource(clean) ? '' : clean;
    // unchanged: no settings write (a flash write and the settings applied again) per click
    if ((stored || officialSource()) === otaSource()) return;
    try {
      await this.client.saveSettings({ update_repo: stored });
      setOtaSource(stored);
    } catch (err) {
      showToast(tf('error_msg', { error: err.message }), 'error');
      throw err;
    }
  }

  async checkSoftwareUpdate() {
    const log = document.getElementById('updateLog');
    const repoInput = document.getElementById('updateRepo')?.value.trim() || '';
    const tokenInput = document.getElementById('updateToken')?.value.trim() || '';
    try {
      if (log) log.textContent = t('checking_update_repo');
      // the field is the update_repo setting: save it, then read VERSION of that source
      await this.saveUpdateRepo(repoInput);
      const remoteVer = await this.fetchOnlineHubVersion(tokenInput);

      // the default source goes as none: the Hub's own (update.sh maps it per system: a v3 Hub
      // keeps its v3 branch, a v4-time64 Hub reads ota4-time64), never the URL the field shows.
      // Its version goes as none too: update.sh picks the branch and follows a v4 Hub across to
      // v4-time64 (VERSION_TIME64), which no branch the browser reads says. A mirror's version
      // is the browser's (the Hub may not reach it).
      const repoArg = this.explicitRepo(repoInput);
      const res = await this.client.checkUpdate(true, repoArg, tokenInput, repoArg ? remoteVer : '');
      const stat = await this.client.getUpdateStatus().catch(() => ({}));
      if (log) {
        const hubVer = String(stat.remote_version || res.remote_version || '').replace(/^v/, '');
        // official: the newer of the two (the Hub's may be the crossing; a failed check there
        // leaves the installed version, and the browser's read still counts)
        const targetVer = repoArg ? (remoteVer || hubVer)
          : (hubVer && (!remoteVer || this.isVersionOlder(remoteVer, hubVer)) ? hubVer : remoteVer);
        const displayRemote = targetVer ? `v${targetVer}` : t('unknown_lc');
        const curVer = stat.current_version || APP_VERSION;
        const hasUpdate = devInvolved(stat) ? Boolean(stat.update_available)
          : Boolean(targetVer && curVer && this.isVersionOlder(curVer, targetVer));
        // up to date: the next major version (v4, VERSION_V4 on the v3 branch), release bundle only
        const nextMajor = String(stat.next_major_version || res.next_major_version || this.onlineNextMajor || '').replace(/^v/, '');
        const showNext = !hasUpdate && Boolean(nextMajor && curVer && nextMajor.split('.')[0] !== String(curVer).replace(/^v/, '').split('.')[0]
          && this.isVersionOlder(curVer, nextMajor));
        const noticeVer = showNext ? nextMajor : targetVer;
        const bundleUrl = hasUpdate || showNext ? this.bundleOnlyUrl(curVer, noticeVer, { ...res, ...stat }) : '';
        this.showBundleNotice(noticeVer, bundleUrl);
        const kernelState = this.kernelRetryState(stat);
        log.textContent = tf('update_check_result', { local: curVer, remote: displayRemote }) + '\n' +
          tf('ver_status', {
            value: kernelState ? `⚠️ ${t(kernelState === 'incomplete' ? 'hub_kernel_incomplete_desc' : 'hub_kernel_retry_desc')}`
              : !hasUpdate && noWayBackText(stat, tf) ? `⚠️ ${noWayBackText(stat, tf)}`
              : !hasUpdate ? `✓ ${t('hub_is_up_to_date')}` + (bundleUrl ? `\n⚠️ ${tf('update_bundle_only', { version: noticeVer })} ${bundleUrl}` : '')
              : bundleUrl ? `⚠️ ${tf('update_bundle_only', { version: targetVer })} ${bundleUrl}`
              : `⚠️ ${tf('update_available_install', { version: displayRemote })}`
          });
      }
    } catch (err) {
      if (log) log.textContent = tf('update_check_failed_msg', { error: err.message });
    }
  }

  async installSoftwareUpdate() {
    const repo = document.getElementById('updateRepo')?.value.trim();
    const token = document.getElementById('updateToken')?.value.trim();
    const log = document.getElementById('updateLog');
    // a release for the release bundle only: the page instead of an install the Hub would refuse.
    // Not for a mirror: the banner is worked out from the official branch, the mirror may hold a
    // release of this major version (the Hub refuses what it has to, update_error says why).
    const official = !repo || /^https:\/\/raw\.githubusercontent\.com\/(?:Harmony-NG|iranl)\/harmony-ng\/ota(4|-beta)?(-time64)?(\/bin\/mips)?\/?$/.test(repo);
    if (this.bannerReleaseUrl && official) {
      if (log) log.textContent = `${t('update_open_release')}: ${this.bannerReleaseUrl}`;
      window.open(this.bannerReleaseUrl, '_blank', 'noopener');
      return;
    }
    if (!await showConfirm(t('update_confirm', 'Download and apply update? Hub services will restart.'), { title: t('software_update'), okText: t('update_btn') })) return;
    const before = await this.client.getUpdateStatus().catch(() => ({}));
    try {
      await this.saveUpdateRepo(repo);
      this.showUpdatingOverlay(t('hub_downloading_update'));
      if (log) log.textContent = t('update_applying', 'Applying software update...');
      await this.client.applyUpdate(token, this.explicitRepo(repo));
    } catch (err) {
      // "busy": an update started elsewhere (another tab) runs already: follow that one
      if (err.status !== 409 || err.data?.status !== 'busy') {
        this.hideUpdatingOverlay();
        if (log) log.textContent = t('update_failed', 'Install failed: ') + err.message;
        showToast(t('update_failed', 'Install failed: ') + err.message, 'error');
        return;
      }
    }
    this.watchHubUpdate(before.current_version || before.version || '');
  }

  /* Follows a Hub update to its end from GET /api/update-status: update_state running (download
   * and install), restarting or unreachable (the services restart; a Hub before update_state
   * reboots instead), failed (update_error), then idle with the version the Hub runs. A Hub older
   * than update_state reports only "updating", which ends before the restart and also on a
   * failure: there only a restart or a newer version counts as done. With login on, the session
   * ends with the restart (it is in RAM): a 401 means the Hub is back, and the watch waits for a
   * new login without asking again (each 401 reopened the login dialog). */
  watchHubUpdate(fromVer = '') {
    if (this.pollTimerActive) return;
    this.pollTimerActive = true;
    const log = document.getElementById('updateLog');
    let started = Date.now();
    let base = fromVer; // the version before the update; unknown: the first answer while it runs
    let target = '';    // update_target of "restarting": the version installed
    let dropAt = 0;     // first sign of a restart (one failed request will do); "running" clears it
    let restartSeen = false; // "restarting", a 401, or two failed requests in a row (one is a blip)
    let failStreak = 0;
    let lastTry = false; // past a limit with no answer: one more request before giving up
    let idleSince = 0;  // reachable, not updating, no restart seen
    let loginToken = null; // the token a 401 refused: no request until a login replaces it
    let timer = null;
    const finish = (msg, kind) => {
      clearTimeout(timer);
      this.pollTimerActive = false;
      this.hideUpdatingOverlay();
      if (log) log.textContent = msg;
      showToast(msg, kind, 6000);
    };
    const tick = async () => {
      if (loginToken !== null) {
        if ((this.client.token || '') === loginToken) return;
        // logged in again: the limits count from now
        loginToken = null;
        started = dropAt = Date.now();
        lastTry = false;
        this.showUpdatingOverlay(t('hub_update_reconnecting'));
      }
      let st = null;
      let unauthorized = false;
      try {
        st = await this.client.getUpdateStatus();
      } catch (err) {
        unauthorized = err?.status === 401;
      }
      if (!this.pollTimerActive) return;
      // the limits after the answer: a page suspended past them still asks once
      const now = Date.now();
      if (unauthorized) {
        if (!dropAt) dropAt = now;
        restartSeen = true;
        loginToken = this.client.token || '';
        this.hideUpdatingOverlay(); // the login dialog must be usable
        if (log) log.textContent = t('hub_update_login_again');
        showToast(t('hub_update_login_again'), 'warning', 8000); // the log is on the System page only
        return;
      }
      const state = !st ? 'unreachable' : (st.update_state || (st.updating ? 'running' : 'idle'));
      const cur = st?.current_version || st?.version || '';
      if (state === 'running' || state === 'restarting') {
        idleSince = 0;
        if (!base) base = cur; // the old daemon still answers: its version is the one before
      }
      failStreak = state === 'unreachable' ? failStreak + 1 : 0;
      if (state === 'running') {
        // a request that failed during the install was a blip
        dropAt = 0;
        restartSeen = false;
      } else if (state === 'restarting' || state === 'unreachable') {
        if (st?.update_target) target = st.update_target;
        if (!dropAt) dropAt = now;
        if (state === 'restarting' || failStreak >= 2) restartSeen = true;
      }
      if (state === 'running' || state === 'restarting' || state === 'unreachable') {
        // install: the Hub's own limit for a running update (30 min); restart: 5 min
        if (now - started > 30 * 60000 || (dropAt && now - dropAt > 5 * 60000)) {
          // the first request after a long suspend can fail (network not up yet): try once more
          if (state !== 'unreachable' || lastTry) {
            finish(t('update_wait_timed_out'), 'warning');
            return;
          }
          lastTry = true;
        } else lastTry = false;
        if (state === 'running') {
          const step = (st.update_step || '').replace(/^\[.\]\s*/, '');
          this.showUpdatingOverlay(step || t('hub_downloading_update'));
          if (log && st.update_step) log.textContent = st.update_step;
        } else {
          this.showUpdatingOverlay(t(state === 'restarting' ? 'hub_update_restarting' : 'hub_update_reconnecting'));
        }
        return;
      }
      if (state === 'failed') {
        finish(tf('hub_update_failed_msg', { error: st.update_error || t('unknown_lc') }), 'error');
        return;
      }
      // done: another version than before (back from a development build is a lower one), or
      // the target reached
      const sameVer = (a, b) => !this.isVersionOlder(a, b) && !this.isVersionOlder(b, a);
      if (cur && ((base && !sameVer(base, cur)) || (target && sameVer(cur, target)) ||
                  (target && !devInvolved(st) && !this.isVersionOlder(cur, target)))) {
        finish(tf('hub_update_complete_ver', { version: cur }), 'success');
        await this.refreshData();
        return;
      }
      if (restartSeen) {
        // without the version before, "still the old one" cannot be told
        if (base || target) finish(tf('hub_update_version_unchanged', { version: cur }), 'warning');
        else finish(tf('hub_update_ended_ver', { version: cur }), 'warning');
        return;
      }
      if (!idleSince) idleSince = now;
      if (now - idleSince > 60000) finish(t('hub_update_no_restart'), 'error');
    };
    // one request at a time: one can take its full timeout while the Hub restarts
    const loop = async () => {
      await tick();
      if (this.pollTimerActive) timer = setTimeout(loop, 3000);
    };
    timer = setTimeout(loop, 3000);
  }

  async rediscoverMqtt() {
    const status = document.getElementById('sysActionStatus');
    try {
      await this.client.saveSystemAction('rediscover');
      if (status) status.innerHTML = `<span style="color:var(--success)">${t('discovery_triggered')}</span>`;
    } catch (err) {
      if (status) status.innerHTML = `<span style="color:var(--danger)">${escapeHtml(tf('error_msg', { error: err.message }))}</span>`;
    }
  }

  async rebootHub() {
    if (this.isUpdating) {
      showToast(t("reboot_blocked_ota"), 'warning');
      return;
    }
    if (!await showConfirm(t('reboot_confirm', 'Are you sure you want to reboot the Harmony Hub?'), { title: t('reboot_hub'), okText: t('reboot') })) return;
    try {
      await this.client.rebootHub();
      alert(t('reboot_sent', 'Reboot command sent to hub. Reconnecting in 30 seconds...'));
    } catch (err) {
      alert(t('reboot_failed', 'Reboot failed: ') + err.message);
    }
  }

  setupFactoryResetModal() {
    const modal = document.getElementById('factoryResetModal');
    const btnOpen = document.getElementById('btnFactoryResetHub');
    const step1 = document.getElementById('resetModalStep1');
    const step2 = document.getElementById('resetModalStep2');
    const progress = document.getElementById('resetModalProgress');
    const btnCancel1 = document.getElementById('btnResetCancel1');
    const btnCancel2 = document.getElementById('btnResetCancel2');
    const btnProceed1 = document.getElementById('btnResetProceed1');
    const btnExecute = document.getElementById('btnResetExecute');
    const inputConfirm = document.getElementById('resetConfirmInput');

    if (!modal || !btnOpen) return;

    const closeModal = () => {
      modal.style.display = 'none';
      if (inputConfirm) inputConfirm.value = '';
    };

    btnOpen.addEventListener('click', () => {
      step1.style.display = 'block';
      step2.style.display = 'none';
      progress.style.display = 'none';
      if (btnExecute) btnExecute.disabled = true;
      if (inputConfirm) inputConfirm.value = '';
      modal.style.display = 'flex';
    });

    btnCancel1?.addEventListener('click', closeModal);
    btnCancel2?.addEventListener('click', closeModal);

    btnProceed1?.addEventListener('click', () => {
      step1.style.display = 'none';
      step2.style.display = 'block';
      if (inputConfirm) {
        inputConfirm.value = '';
        setTimeout(() => inputConfirm.focus(), 100);
      }
    });

    inputConfirm?.addEventListener('input', () => {
      if (btnExecute) {
        btnExecute.disabled = (inputConfirm.value.trim().toUpperCase() !== 'RESET');
      }
    });

    btnExecute?.addEventListener('click', async () => {
      if (inputConfirm.value.trim().toUpperCase() !== 'RESET') return;
      step2.style.display = 'none';
      progress.style.display = 'block';
      try {
        await this.client.saveSystemAction('factory_reset', { confirm: 'RESET' });
      } catch (err) {
        if (err && err.status >= 400) {
          closeModal();
          showToast(err.message || t('error'), 'error');
        }
        // Otherwise Hub reboots quickly and connection drops
      }
    });
  }

  /* -------------------------------------------------------------
   * 13. Saved Hubs View (Multi-Hub Manager)
   * ------------------------------------------------------------- */
  async renderHubsList() {
    const list = document.getElementById('hubsList');
    if (!list) return;

    document.getElementById('btnScanHubs')?.addEventListener('click', () => this.scanNetwork(false));
    document.getElementById('btnStopScan')?.addEventListener('click', () => this.stopNetworkScan());

    const hubs = await getSavedHubs();
    if (!hubs.length) {
      list.innerHTML = `<div class="muted" style="padding: 16px;">${escapeHtml(t('no_saved_hubs_yet'))}</div>`;
      return;
    }

    list.innerHTML = hubs.map(h => {
      const isCur = this.activeHub && this.activeHub.id === h.id;
      return `
        <div class="card" style="display: flex; justify-content: space-between; align-items: center; margin-bottom: 8px;">
          <div>
            <div style="display: flex; align-items: center; gap: 8px;">
              <strong>${escapeHtml(h.name)}</strong>
              ${isCur ? `<span class="badge ok">${t('active_lc')}</span>` : ''}
            </div>
            <div class="muted mini">${escapeHtml(h.host)}:${escapeHtml(h.port || 8080)}</div>
          </div>
          <div style="display: flex; gap: 6px;">
            ${!isCur ? `<button type="button" class="btn btn-xs btn-primary btn-select-hub" data-id="${h.id}">${t('connect')}</button>` : ''}
            <button type="button" class="btn btn-xs btn-secondary btn-edit-hub" data-id="${h.id}">${t('edit')}</button>
            <button type="button" class="btn btn-xs btn-danger btn-delete-hub" data-id="${h.id}">✕</button>
          </div>
        </div>
      `;
    }).join('');

    list.querySelectorAll('.btn-select-hub').forEach(b => {
      b.addEventListener('click', async () => {
        await setActiveHubId(b.getAttribute('data-id'));
        await this.loadActiveHub();
        this.renderHubsList();
      });
    });

    list.querySelectorAll('.btn-edit-hub').forEach(b => {
      b.addEventListener('click', () => {
        const h = hubs.find(x => x.id === b.getAttribute('data-id'));
        if (h) this.openEditHubModal(h);
      });
    });

    list.querySelectorAll('.btn-delete-hub').forEach(b => {
      b.addEventListener('click', async () => {
        const id = b.getAttribute('data-id');
        if (await showConfirm(t('delete_hub_profile_confirm', 'Delete this hub profile?'), { title: t('delete_hub_profile', 'Delete Hub Profile'), okText: t('delete', 'Delete') })) {
          const gone = hubs.find(x => x.id === id);
          if (gone && gone.token && !(await revokeAppToken(hubBaseUrl(gone), gone))) {
            showToast(t('app_token_not_deleted', 'The previous login could not be deleted on the Hub: an admin can delete it in the token list.'), 'warning', 6000);
          }
          await deleteHub(id);
          await this.loadActiveHub();
          this.renderHubsList();
        }
      });
    });
  }

  openAddHubModal() {
    const defaultHost = (typeof window !== 'undefined' && window.location && window.location.hostname && window.location.hostname !== 'localhost' && window.location.hostname !== '127.0.0.1') ? window.location.hostname : '';
    this.openEditHubModal({ id: 'hub_' + Date.now(), name: 'Harmony Hub', host: defaultHost, port: 8089, wsPort: 8089 }, false);
  }

  async scanNetwork(autoSelect = false) {
    if (this.isScanningNetwork) return;
    this.isScanningNetwork = true;

    const box = document.getElementById('hubScanStatusBox');
    const title = document.getElementById('hubScanTitle');
    const sub = document.getElementById('hubScanSub');
    const btnScan = document.getElementById('btnScanHubs');
    const btnLabel = document.getElementById('scanHubsLabel');
    const btnIcon = document.getElementById('scanHubsIcon');

    if (box) box.style.display = 'block';
    if (btnScan) btnScan.disabled = true;
    if (btnLabel) btnLabel.textContent = t('scanning_ellipsis');
    if (btnIcon) btnIcon.textContent = '⏳';

    this._cancelScan = false;

    const subnets = new Set();

    // 1. Current host from browser URL / WebView hostname
    if (typeof window !== 'undefined' && window.location && window.location.hostname) {
      const host = window.location.hostname;
      if (/^\d+\.\d+\.\d+\.\d+$/.test(host) && !host.startsWith('127.')) {
        const parts = host.split('.');
        subnets.add(`${parts[0]}.${parts[1]}.${parts[2]}`);
      }
    }

    // 2. Active or previously configured hubs
    if (this.activeHub && this.activeHub.host && /^\d+\.\d+\.\d+\.\d+$/.test(this.activeHub.host)) {
      if (!this.activeHub.host.startsWith('127.')) {
        const parts = this.activeHub.host.split('.');
        subnets.add(`${parts[0]}.${parts[1]}.${parts[2]}`);
      }
    }
    const saved = await getSavedHubs();
    for (const h of saved) {
      if (h.host && /^\d+\.\d+\.\d+\.\d+$/.test(h.host) && !h.host.startsWith('127.')) {
        const parts = h.host.split('.');
        subnets.add(`${parts[0]}.${parts[1]}.${parts[2]}`);
      }
    }

    // 3. Local interface IPs detected via WebRTC
    try {
      const localIps = await this.detectLocalIps();
      for (const ip of localIps) {
        if (/^\d+\.\d+\.\d+\.\d+$/.test(ip) && !ip.startsWith('127.')) {
          const parts = ip.split('.');
          subnets.add(`${parts[0]}.${parts[1]}.${parts[2]}`);
        }
      }
    } catch { }

    // 4. Fallback only if no network subnet could be detected (e.g. localhost file:// with no saved hubs)
    if (subnets.size === 0) {
      subnets.add('192.168.1');
    }

    let foundCount = 0;
    const subnetList = Array.from(subnets);

    for (const subnet of subnetList) {
      if (this._cancelScan) break;
      if (title) title.textContent = tf('scanning_subnet_port', { subnet: subnet });
      if (sub) sub.textContent = tf('checking_health_found', { count: foundCount });

      const ips = [];
      for (let i = 1; i <= 254; i++) {
        ips.push(`${subnet}.${i}`);
      }

      const concurrency = 35;
      for (let i = 0; i < ips.length; i += concurrency) {
        if (this._cancelScan) break;
        const batch = ips.slice(i, i + concurrency);
        await Promise.all(batch.map(async (ip) => {
          if (this._cancelScan) return;
          const res = await HarmonyClient.checkHubHealth(ip, 8089, 1400);
          if (res.ok) {
            const hubName = await HarmonyClient.fetchHubName(ip, 8089, 1800);
            const hubId = 'hub_' + ip.replace(/\./g, '_');
            const foundHub = {
              id: hubId,
              name: hubName,
              host: ip,
              port: 8089,
              wsPort: 8089
            };
            await saveHub(foundHub);
            foundCount++;

            showToast(tf('found_hub', { name: hubName, ip: ip }, 'Found Harmony Hub: {name} ({ip})'), 'success', 3000);
            await this.renderHubsList();

            if (autoSelect || !this.activeHub || !this.activeHub.host) {
              await setActiveHubId(hubId);
              await this.loadActiveHub();
            }
          }
        }));
      }

      if (foundCount > 0 && subnetList.indexOf(subnet) === 0) {
        break;
      }
    }

    this.isScanningNetwork = false;
    if (box) box.style.display = 'none';
    if (btnScan) btnScan.disabled = false;
    if (btnLabel) btnLabel.textContent = t('scan_network');
    if (btnIcon) btnIcon.textContent = '🔍';

    if (foundCount > 0) {
      showToast(tf('scan_complete_added', { count: foundCount }, 'Network scan complete! Added {count} Harmony Hub(s).'), 'success');
      await this.renderHubsList();
    } else if (!this._cancelScan) {
      showToast(t("scan_complete_none"), 'warning');
      if (!this.activeHub || !this.activeHub.host) {
        this.switchTab('hubs');
      }
    }
  }

  stopNetworkScan() {
    this._cancelScan = true;
    const box = document.getElementById('hubScanStatusBox');
    if (box) box.style.display = 'none';
    const btnScan = document.getElementById('btnScanHubs');
    if (btnScan) btnScan.disabled = false;
    const btnLabel = document.getElementById('scanHubsLabel');
    if (btnLabel) btnLabel.textContent = t('scan_network');
    const btnIcon = document.getElementById('scanHubsIcon');
    if (btnIcon) btnIcon.textContent = '🔍';
  }

  async detectLocalIps() {
    const ips = [];
    if (typeof RTCPeerConnection === 'undefined') return ips;
    try {
      const pc = new RTCPeerConnection({ iceServers: [] });
      pc.createDataChannel('');
      const offer = await pc.createOffer();
      await pc.setLocalDescription(offer);

      await new Promise((resolve) => {
        const timer = setTimeout(() => {
          try { pc.close(); } catch { }
          resolve();
        }, 1200);

        pc.onicecandidate = (e) => {
          if (!e || !e.candidate || !e.candidate.candidate) return;
          const m = e.candidate.candidate.match(/\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b/);
          if (m && !m[0].startsWith('127.')) {
            ips.push(m[0]);
          }
        };

        pc.onicegatheringstatechange = () => {
          if (pc.iceGatheringState === 'complete') {
            clearTimeout(timer);
            try { pc.close(); } catch { }
            resolve();
          }
        };
      });
    } catch { }
    return ips;
  }

  openEditHubModal(h, isEdit = true) {
    if (!h) h = {};
    if (!h.id) h.id = 'hub_' + Date.now();
    let modal = document.getElementById('hubModal');
    if (!modal) {
      modal = document.createElement('div');
      modal.id = 'hubModal';
      modal.style.cssText = 'position:fixed;top:0;left:0;width:100%;height:100%;background:rgba(0,0,0,0.7);z-index:2000;display:flex;align-items:center;justify-content:center;padding:16px;';
      document.body.appendChild(modal);
    }

    modal.innerHTML = `
      <div class="card" style="width:100%;max-width:380px;">
        <h3 style="font-size:16px;margin-bottom:12px;">${isEdit ? t('edit_hub_profile') : t('add_new_harmony_hub')}</h3>
        <label>${t('hub_name', 'Hub Name')}</label><input id="hubFormName" class="form-control" value="${escapeHtml(h.name || '')}">
        <label>${t('ip_address_host_lbl', 'IP Address / Host')}</label><input id="hubFormHost" class="form-control" value="${escapeHtml(h.host || '')}">
        <label>${t('http_port_lbl', 'HTTP Port')}</label><input id="hubFormPort" type="number" class="form-control" value="${escapeHtml(h.port || 8089)}">
        <label>${t('user_optional_lbl', 'Username (Optional)')}</label><input id="hubFormUser" class="form-control" value="${escapeHtml(h.username || '')}">
        <label>${t('pwd_optional_lbl', 'Password (Optional)')}</label><input id="hubFormPass" type="password" class="form-control" autocomplete="current-password" placeholder="${h.token ? escapeHtml(t('hub_login_kept_placeholder', 'Logged in: leave empty to keep')) : ''}">
        <div class="muted mini" style="margin-top:4px;">${t('hub_password_not_saved', 'The password is not saved: the app keeps an access token instead.')}</div>
        <div id="hubTestStatus" class="subtle" style="margin-top:8px;"></div>
        <div class="actions" style="margin-top:14px;display:flex;justify-content:space-between;">
          <div style="display:flex;gap:6px;">
            <button type="button" id="btnHubSave" class="btn btn-sm btn-primary">${t('save_hub_btn')}</button>
            <button type="button" id="btnHubTest" class="btn btn-sm btn-secondary">${t('test')}</button>
          </div>
          <button type="button" id="btnHubCancel" class="btn btn-sm btn-ghost">${t('cancel')}</button>
        </div>
      </div>
    `;

    modal.style.display = 'flex';
    const close = () => { modal.style.display = 'none'; };
    modal.querySelector('#btnHubCancel').onclick = close;

    const readAddress = () => {
      const host = modal.querySelector('#hubFormHost');
      const port = modal.querySelector('#hubFormPort');
      const endpoint = parseHubAddress(host.value, port.value);
      if (!endpoint) {
        modal.querySelector('#hubTestStatus').textContent = tf('tpl_field_invalid', {
          field: t('ip_address_host_lbl') + ' / ' + t('http_port_lbl')
        });
        return null;
      }
      host.value = endpoint.host;
      port.value = String(endpoint.port);
      return endpoint;
    };

    modal.querySelector('#btnHubTest').onclick = async () => {
      const address = readAddress();
      if (!address) return;
      const stat = modal.querySelector('#hubTestStatus');
      stat.textContent = t('testing_connection');
      const c = new HarmonyClient({
        ...address,
        username: modal.querySelector('#hubFormUser').value.trim(),
        password: modal.querySelector('#hubFormPass').value.trim()
      });
      // the app sends no password with requests: a typed one is checked with one login that is
      // ended at once (nothing is kept)
      c.testConnection = withLoginCheck(c, modal.querySelector('#hubFormUser').value.trim(), modal.querySelector('#hubFormPass').value);
      const res = await c.testConnection().finally(() => c.disconnectWebSocket());
      if (res.ok) stat.innerHTML = `<span style="color:var(--success)">✓ ${t('connected_excl')}</span>`;
      else stat.innerHTML = `<span style="color:var(--danger)">✗ ${escapeHtml(res.error)}</span>`;
    };

    modal.querySelector('#btnHubSave').onclick = async () => {
      const address = readAddress();
      if (!address) return;
      const stat = modal.querySelector('#hubTestStatus');
      const next = {
        ...h,
        name: modal.querySelector('#hubFormName').value.trim() || 'Harmony Hub',
        ...address,
        username: modal.querySelector('#hubFormUser').value.trim()
      };
      if (!h.wsPort || h.wsPort === h.port) next.wsPort = address.port;
      delete next.password;
      // The login as stored now, in the profile this save replaces (the same id, or the same
      // address, as saveHub() matches): the dialog's copy can be older than a login made since
      const stored = await getSavedHubs();
      const prev = (next.id && stored.find(x => x.id === next.id)) || stored.find(x => x.host === next.host) || null;
      next.token = prev && prev.token ? prev.token : null;
      next.tokenId = prev && prev.tokenId ? prev.tokenId : null;
      const prevUser = prev ? (prev.username || '') : '';
      let oldKept = false;
      const password = modal.querySelector('#hubFormPass').value;
      if (password) {
        // The password is used once, to create the app's access token; only the token is saved
        stat.textContent = t('hub_logging_in', 'Logging in...');
        let r;
        const replace = prev && prev.token ? { baseUrl: hubBaseUrl(prev), hub: prev } : null;
        try {
          r = await createAppToken(hubBaseUrl(next), next.username, password, { replace });
        } catch (err) {
          // the old token is gone on the Hub already: do not keep it in the profile
          if (err.oldRevoked && prev) await saveHub({ ...prev, token: null, tokenId: null });
          stat.innerHTML = `<span style="color:var(--danger)">✗ ${escapeHtml(err.message)}</span>`;
          return;
        }
        oldKept = await finishReplace(r, replace);
        Object.assign(next, { username: r.username || next.username }, loginFields(r));
      } else if (prev && prev.token) {
        if (next.username !== prevUser) {
          // the token is the other account's login
          stat.innerHTML = `<span style="color:var(--danger)">✗ ${escapeHtml(t('hub_password_for_user', 'Type the password to log in as the new user.'))}</span>`;
          return;
        }
        if (next.host !== prev.host || next.port !== (prev.port || 8089)) {
          // a token belongs to one Hub
          oldKept = !(await revokeAppToken(hubBaseUrl(prev), prev));
          Object.assign(next, loginFields(null));
        }
      }
      if (oldKept) showToast(t('app_token_not_deleted', 'The previous login could not be deleted on the Hub: an admin can delete it in the token list.'), 'warning', 6000);
      Object.keys(h).forEach(k => delete h[k]);
      Object.assign(h, next);
      await saveHub(h);
      await setActiveHubId(h.id);
      await this.loadActiveHub();
      close();
      this.renderHubsList();
    };
  }
}
