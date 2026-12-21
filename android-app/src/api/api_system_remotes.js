import { hubFetch } from '../hub_http.js';
import { t } from '../i18n.js';
import { HarmonyClientActivitiesDevices } from './api_activities_devices.js';
import { createAppToken, revokeAppToken, loginFields, finishReplace } from '../app_token.js';
import { saveHub, getSavedHubs } from '../storage.js';

// POST /api/commands-batch takes a body of at most 64 KB (HTTP_BODY_MAX, http_server.c): a long
// list (an air conditioner file has hundreds of codes) goes in pieces of about 60 KB. Stops at
// the first piece the Hub refuses (also with an HTTP error, which request() throws); count is
// what was saved before it, error the Hub's reason.
export async function postBatchPieces(commands, post, limit = 60000) {
  const enc = new TextEncoder();
  const pieces = [];
  let cur = [], size = 0;
  for (const c of commands) {
    const n = enc.encode(JSON.stringify(c)).length + 1;
    if (cur.length && size + n > limit) { pieces.push(cur); cur = []; size = 0; }
    cur.push(c);
    size += n;
  }
  if (cur.length) pieces.push(cur);
  let count = 0, res = { ok: true };
  for (const piece of pieces) {
    try {
      res = await post(piece);
    } catch (err) {
      return { ok: false, count, error: err.message, status: err.status };
    }
    if (!res || !res.ok) return { ...(res || {}), ok: false, count };
    count += Number(res.count) || piece.length;
  }
  return { ...res, ok: true, count };
}

export class HarmonyClientSystemRemotes extends HarmonyClientActivitiesDevices {
  /* Homatics B25 / Physical BT Remote Mapping */
  async getRemoteMappings() {
    return this.request('/api/remote-mapping');
  }

  async saveRemoteMappings(data) {
    return this.postJson('/api/remote-mapping-save', data);
  }

  async getUiRemoteLayout() {
    return this.request('/api/ui-remote-layout');
  }

  async saveUiRemoteLayout(layouts) {
    return this.postJson('/api/ui-remote-layout', layouts);
  }

  /* Harmony Touchscreen / Companion RF Remote & Mapping */
  async getRFMapping(slot = 1) {
    return this.request(`/api/rf-mapping?slot=${slot}`);
  }

  async saveRFMapping(data, slot = 1) {
    return this.postJson(`/api/rf-mapping-save?slot=${slot}`, data);
  }

  async copyRFMapping(fromSlot, toSlot, opts = null) {
    if (opts && typeof opts === 'object') {
      return this.postJson(`/api/rf-mapping-copy?from=${fromSlot}&to=${toSlot}`, {
        from: fromSlot,
        to: toSlot,
        ...opts,
      });
    }
    return this.request(`/api/rf-mapping-copy?from=${fromSlot}&to=${toSlot}`, { method: 'POST' });
  }

  async getHealth() {
    return this.request('/health');
  }

  async getRfStatus() {
    return this.request('/api/rf/status');
  }

  async pushRfConfig() {
    return this.request('/api/rf/push-config', { method: 'POST' });
  }

  async pullRfConfig(slot = 1) {
    return this.request(`/api/rf/pull-config?slot=${slot}`, { method: 'POST' });
  }

  async getRfOtaStatus() {
    return this.request('/api/rf/ota-status');
  }

  async startRfOta(slot = 1) {
    return this.request(`/api/rf/ota-start?slot=${slot}`, { method: 'POST' });
  }

  async pairRfRemote(slot = 0) {
    const url = slot > 0 ? `/api/rf/pair?slot=${slot}` : '/api/rf/pair';
    return this.request(url, { method: 'POST' });
  }

  async stopPairRfRemote() {
    return this.request('/api/rf/stop-pair', { method: 'POST' });
  }

  async unpairRfRemote(slot = 0) {
    const url = slot > 0 ? `/api/rf/unpair?slot=${slot}` : '/api/rf/unpair';
    return this.request(url, { method: 'POST' });
  }

  async scanBtRemote() {
    return this.request('/api/remote-scan', { method: 'POST' });
  }

  async stopScanBtRemote() {
    return this.request('/api/remote-scan-stop', { method: 'POST' });
  }

  async pairBtRemote(bdaddr, transport = 32) {
    return this.postForm('/api/remote-pair', { bdaddr: bdaddr || '', transport: String(transport) });
  }

  async getBtRemotePairStatus() {
    return this.request('/api/remote-pair-status');
  }

  /* Forget the pinned BLE remote: hub_btstack drops its address, bond and target */
  async unpairBtRemote() {
    return this.request('/api/remote-unpair', { method: 'POST' });
  }

  /* IR Setup & Learning */
  async captureIr() {
    /* the Hub waits up to 10 s for a button press (plus up to 5 s for an IR send to finish) */
    return this.request('/api/capture', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ timeout: 10 }),
      timeout: 20000
    });
  }

  async testLearnedIr(data) {
    return this.postJson('/api/ir-test-learned', data);
  }

  async saveLearnedCommand(data) {
    return this.postForm('/ir/command', this.withCommandTransport(data));
  }

  /* A command saved for the combined device open in the studio goes over the transport chosen
     there (commandTransport: {deviceId, transport}, set by the studio); a command that names
     its own transport keeps it */
  withCommandTransport(data) {
    const ct = this.commandTransport;
    if (!ct || !data || String(data.deviceId) !== String(ct.deviceId)) return data;
    const out = { ...data };
    if (!out.transport && ct.transport) out.transport = ct.transport;
    if ((out.transport === 'plugin' || ct.transport === 'plugin') && !out.plugin && ct.plugin) out.plugin = ct.plugin;
    return out;
  }

  // config goes as one JSON field: copied flat on top, a config key named like a device field
  // (name, deviceId) replaced it
  async saveNewDevice(data) {
    // a combined device's "transports" is a list: a form would send "ir,bt", which the Hub refuses
    if (Array.isArray(data.transports)) return this.postJson('/ir/new-device', data);
    const payload = { ...data };
    if (data.config && typeof data.config === 'object') {
      payload.config = JSON.stringify(data.config);
    }
    if (data.plugins && typeof data.plugins === 'object') {
      payload.plugins = JSON.stringify(data.plugins);
    }
    if (data.commands && typeof data.commands === 'object') {
      payload.commands = JSON.stringify(data.commands);
    }
    return this.postForm('/ir/new-device', payload);
  }

  async saveDeviceDetails(data) {
    const payload = { ...data };
    if (data.config && typeof data.config === 'object') {
      payload.config = JSON.stringify(data.config);
    }
    if (data.plugins && typeof data.plugins === 'object') {
      payload.plugins = JSON.stringify(data.plugins);
    }
    if (data.commands && typeof data.commands === 'object') {
      payload.commands = JSON.stringify(data.commands);
    }
    // a list as JSON text, as "commands" ("[]" removes it)
    if (Array.isArray(data.inputs)) {
      payload.inputs = JSON.stringify(data.inputs);
    }
    return this.postForm('/ir/device', payload);
  }

  async deleteDevice(deviceId) {
    return this.postForm(`/ir/delete-device?id=${encodeURIComponent(deviceId)}`, { deviceId, id: deviceId });
  }

  // JSON: the sequences are arrays of steps, which a form post sent as "[object Object]"
  // (the Hub kept the stored sequences)
  async saveDevicePower(data) {
    return this.postJson('/ir/device-power', data);
  }

  async deleteCommand(deviceId, command, opts = {}) {
    const body = { deviceId, command };
    if (opts && opts.commandId) body.commandId = String(opts.commandId);
    if (opts && opts.transport) body.transport = String(opts.transport);
    if (opts && opts.plugin) body.plugin = String(opts.plugin);
    return this.postForm('/ir/delete-command', body);
  }

  async saveBatchCommands(deviceId, commands) {
    const list = (commands || []).map(c => this.withCommandTransport({ ...c, deviceId }))
      .map(({ deviceId: _d, ...c }) => c);
    return postBatchPieces(list, cmds => this.postJson('/api/commands-batch', { deviceId: String(deviceId), commands: cmds }));
  }

  /* Bulk IR Lab */

  /* MQTT */
  async getMqttStatus() {
    const data = await this.request('/api/mqtt-status');
    if (!data) return { connected: false, enabled: false };
    const cfg = data.config || {};
    return {
      connected: Boolean(data.connected),
      /* the saved switch, not the broker host: a host stays set while MQTT is off */
      enabled: Boolean(data.connected || cfg.enabled),
      broker: data.broker || data.host || cfg.host || '',
      port: data.port || cfg.port || 1883,
      baseTopic: data.baseTopic || cfg.baseTopic || 'harmony/hub',
      /* only what the Hub said, null without: no default to show as the Hub's topic */
      reportedBaseTopic: data.baseTopic || cfg.baseTopic || null,
      config: {
        enabled: Boolean(cfg.enabled),
        host: data.broker || data.host || cfg.host || '',
        port: data.port || cfg.port || 1883,
        username: data.username || cfg.username || '',
        baseTopic: data.baseTopic || cfg.baseTopic || 'harmony/hub',
        clientId: data.clientId || cfg.clientId || data.defaultClientId || '',
        discoveryPrefix: data.discoveryPrefix || cfg.discoveryPrefix || 'homeassistant',
        haDiscovery: data.haDiscovery !== undefined ? Boolean(data.haDiscovery) : (cfg.haDiscovery !== undefined ? Boolean(cfg.haDiscovery) : true),
        v2: Boolean(data.v2)
      }
    };
  }

  async saveDeviceMqtt(data) {
    return this.postForm('/ir/device-mqtt', data);
  }

  async testDeviceMqtt(params = {}) {
    const data = typeof params === 'object' ? params : { deviceId: String(params) };
    return this.postJson('/api/device-mqtt-test', data);
  }

  async saveMqtt(data) {
    return this.postForm('/mqtt', data);
  }

  /* HTTP(S) and TCP devices: connection settings (JSON: httpHeaders is a list) */
  async saveDeviceNet(data) {
    return this.postJson('/api/device-save', data);
  }

  /* transport: "http" | "tcp", the connection of a combined device to test without a command */
  async testDeviceNet(deviceId, command, transport) {
    const data = { id: String(deviceId) };
    if (command) data.command = command;
    if (transport) data.transport = transport;
    // the Hub waits up to about 4 times netTimeoutMs (62 s at most): longer than the 12 s default
    return this.postJson('/api/device-net-test', data, { timeout: 65000 });
  }

  async forgetDeviceNetPin(deviceId, transport) {
    return this.postJson('/api/device-net-pin-forget', { id: String(deviceId), ...(transport ? { transport } : {}) });
  }

  /* Network (Wi-Fi & Ethernet) */
  async getNetworkStatus() {
    const data = await this.request('/api/network-status');
    const fallbackHost = (typeof window !== 'undefined' && window.location && window.location.hostname) ? window.location.hostname : '127.0.0.1';
    if (!data) return { ip: fallbackHost, connection_type: 'Wi-Fi' };
    return {
      ip: data.ip || fallbackHost,
      connection_type: data.connection_type || ((data.mode === 'wifi') ? 'Wi-Fi' : 'Ethernet'),
      active_interface: data.active_interface || ((data.mode === 'wifi') ? 'ath0' : 'eth2'),
      wifi_connected: data.wifi_connected !== undefined ? data.wifi_connected : true,
      usb_host_mode: data.usb_host_mode || false,
      eth_present: data.eth_present || false,
      eth_onboard: data.eth_onboard || false,
      eth_carrier: data.eth_carrier || false,
      eth_interface: data.eth_interface || '',
      eth_ip: data.eth_ip || '',
      eth_mask: data.eth_mask || '',
      eth_mac: data.eth_mac || '',
      wifi_interface: data.wifi_interface || 'ath0',
      wifi_ip: data.wifi_ip || '',
      wifi_mask: data.wifi_mask || '',
      wifi_mac: data.wifi_mac || '',
      wifi_ssid: data.wifi_ssid || '',
      wifi_country: data.wifi_country !== undefined ? data.wifi_country : undefined,
      netmask: data.netmask || '255.255.255.0',
      gateway: data.gateway || '',
      mac: data.mac || '',
      ifconfig: data.ifconfig || '',
      config: data.config || null,
      wifi_usb_adapter: data.wifi_usb_adapter === true,
      // null: a Hub that keeps no fallback networks (older firmware)
      wifi_fallbacks: Array.isArray(data.wifi_fallbacks) ? data.wifi_fallbacks : null
    };
  }

  async saveEthernet(data) {
    return this.postForm('/ethernet', data);
  }

  /* Data and cache on a USB stick: state, and scan|setup|disable (background job) */
  async getUsbStorage() {
    return this.request('/api/usb-storage');
  }

  async usbStorageAction(action, extra = {}) {
    return this.postJson('/api/usb-storage', { action, ...extra });
  }

  /* Kernel module packages (docs/KERNEL_PACKAGES.md): drivers the Hub downloads on demand */
  async getKernelPackages() {
    return this.request('/api/kernel-packages');
  }

  async kernelPackageAction(action, name) {
    return this.postJson('/api/kernel-packages', { action, name });
  }

  async scanWifi() {
    return this.request('/api/wifi-scan');
  }

  async testWifi(data) {
    return this.postForm('/api/wifi-test', data);
  }

  async setWifiCountry(country) {
    return this.postJson('/api/wifi-country', { country }, { timeout: 45000 });
  }

  /* a stored fallback network out of both wpa_supplicant files */
  async forgetWifi(ssid) {
    return this.postJson('/api/wifi-forget', { ssid });
  }

  async saveWifi(data) {
    // the Hub tests the network first when applying: up to about 15 s
    return this.postForm('/wifi', data, { timeout: 45000 });
  }

  /* Backup & Restore */
  getExportUrl(target) {
    return `/export/${target}`;
  }

  async fetchExportText(target) {
    return this.request(`/export/${target}`);
  }

  async restoreBackup(target, payload, restoreNetwork = false) {
    let parsed = payload;
    if (typeof payload === 'string') {
      try { parsed = JSON.parse(payload); } catch { }
    }
    return this.postJson('/import', { target, payload: parsed, restore_network: !!restoreNetwork }, { timeout: 30000 });
  }

  /* System & Maintenance */
  async getSystemDisk() {
    const data = await this.request('/api/disk-space');
    if (!data) return { total_kb: 5120, free_kb: 2048, cache_total_kb: 5120, cache_free_kb: 1945, output: '2.0MB free' };
    const freeMb = (data.free_kb / 1024).toFixed(1);
    const totalMb = (data.total_kb / 1024).toFixed(1);
    const usedMb = ((data.total_kb - data.free_kb) / 1024).toFixed(1);
    const cacheFreeMb = data.cache_free_kb ? (data.cache_free_kb / 1024).toFixed(1) : '0.0';
    const cacheTotalMb = data.cache_total_kb ? (data.cache_total_kb / 1024).toFixed(1) : '0.0';
    const cacheUsedMb = (data.cache_total_kb && data.cache_free_kb) ? ((data.cache_total_kb - data.cache_free_kb) / 1024).toFixed(1) : '0.0';
    const totalCombinedFreeMb = (parseFloat(freeMb) + parseFloat(cacheFreeMb)).toFixed(1);
    const totalCombinedMb = (parseFloat(totalMb) + parseFloat(cacheTotalMb)).toFixed(1);

    return {
      ...data,
      freeMb,
      totalMb,
      usedMb,
      cacheFreeMb,
      cacheTotalMb,
      cacheUsedMb,
      totalCombinedFreeMb,
      totalCombinedMb,
      // one file system for data and cache (Linux 6.18 system): cache_* are 0
      output: `Data: ${freeMb}MB free (${totalMb}MB)` + (data.cache_total_kb ? ` | Cache: ${cacheFreeMb}MB free (${cacheTotalMb}MB)` : '')
    };
  }

  async getWebUiHtml() {
    return this.request('/index.html');
  }

  async saveSystemAction(action, extra = {}) {
    return this.postForm('/system', { action, ...extra });
  }

  async getAuthMe() {
    return this.request('/api/auth/me');
  }

  async getUsers() {
    return this.request('/api/users');
  }

  async saveUser(user) {
    return this.postJson('/api/users', user);
  }

  async deleteUser(username) {
    return this.postJson('/api/users/delete', { username });
  }

  async getServices() {
    return this.request('/api/services');
  }

  async toggleRfService(enable) {
    return this.postJson('/api/services/rf-toggle', { enable: Boolean(enable) });
  }

  async toggleBtService(enable) {
    return this.postJson('/api/services/bt-toggle', { enable: Boolean(enable) });
  }

  async getLogs(source = 'daemon') {
    return this.request(`/api/logs?source=${encodeURIComponent(source)}`);
  }

  async getSystemInfo() {
    return this.request('/api/system-info');
  }

  async rebootHub() {
    return this.saveSystemAction('reboot');
  }

  async getUpdateStatus() {
    return this.request('/api/update-status');
  }

  async checkUpdate(force = false, repo = '', token = '', remoteVersion = '') {
    return this.postForm('/api/update-check-state', {
      check: force ? '1' : '0',
      repo: repo || '',
      token: token || '',
      remote_version: remoteVersion || ''
    });
  }

  /* channel: "stable" | "beta" | "nightly", or a request body such as { channel: 'pr', pr: 317 } */
  async setUpdateChannel(channel) {
    return this.postForm('/api/update-channel', typeof channel === 'object' && channel ? channel : { channel });
  }

  /* The published development builds of this Hub's platform (admin, authentication on) */
  async getDevBuilds() {
    return this.request('/api/update-dev-builds');
  }

  async applyUpdate(token = '', repo = '') {
    return this.postForm('/api/update-apply', { token: token || '', repo: repo || '' });
  }

  async getIcons() {
    return this.request('/api/icons');
  }

  async getCustomIcons() {
    return this.request('/api/custom-icons');
  }

  async uploadCustomIcon(type, id, image_base64, name = null) {
    const payload = { type, id, image_base64 };
    if (name) payload.name = name;
    return this.request('/api/custom-icons', {
      method: 'POST',
      body: JSON.stringify(payload)
    });
  }

  async deleteCustomIcon(id, type = 'activity') {
    const qs = String(id).toLowerCase().endsWith('.png')
      ? `filename=${encodeURIComponent(id)}`
      : `id=${encodeURIComponent(id)}&type=${encodeURIComponent(type)}`;
    return this.request(`/api/custom-icons?${qs}`, {
      method: 'DELETE'
    });
  }

  async getIconsArchive() {
    const url = this.buildUrl('/api/icons/archive');
    const headers = {};
    if (this.authHeader) headers['Authorization'] = this.authHeader;
    const res = await hubFetch(url, { headers, responseType: 'arraybuffer' });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    return await res.arrayBuffer();
  }

  async getStatus() {
    return this.request('/api/status');
  }

  async getSettings() {
    return this.request('/api/settings');
  }

  async saveSettings(settings) {
    return this.postJson('/api/settings', settings);
  }

  /* one press, as a tap of a saved command: repeats is its N (a device's pressMinRepeats, 0 included); left out, 3 as for a device without one */
  async sendDirectPronto(prontoHex, port = 7, repeats) {
    const n = Number(repeats);
    return this.postJson('/api/ir-send', { pronto: String(prontoHex), port: Number(port) || 7, ...(repeats != null && repeats !== '' && Number.isInteger(n) && n >= 0 ? { repeats: n } : {}) });
  }

  async blastPronto(prontoHex, devId = null, port = 7, repeats) {
    return this.sendDirectPronto(prontoHex, port, repeats);
  }

  async login(username, password) {
    if (this.isNativeApp && this.hub && this.hub.host) return this.loginApp(username, password);
    const res = await fetch(this.baseUrl ? `${this.baseUrl}/api/auth/token` : '/api/auth/token', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username, password })
    });
    const data = await res.json();
    if (!res.ok || !data.ok) {
      throw new Error(data.error || t('login_failed'));
    }
    this.token = data.access_token;
    this.authHeader = `Bearer ${this.token}`;
    if (typeof localStorage !== 'undefined') {
      localStorage.setItem('harmony_auth_token', this.token);
      localStorage.setItem('harmony_auth_user', data.username || username);
      localStorage.setItem('harmony_auth_role', data.role || 'admin');
    }
    this.connectWebSocket(true);
    return data;
  }

  // App: trade the password for an access token, keep only the token in the Hub profile
  async loginApp(username, password) {
    // the profile as stored now (the client's copy can be older)
    const old = (this.hub.id && (await getSavedHubs()).find(h => h.id === this.hub.id)) || this.hub;
    // the previous login is dropped: deleted on the Hub before the new token is made
    const replace = { baseUrl: this.baseUrl, hub: old };
    let r;
    try {
      r = await createAppToken(this.baseUrl, username, password, { replace });
    } catch (err) {
      if (err.oldRevoked) {
        // the old token is gone on the Hub: forget it, the app asks for the login again
        const hub = { ...this.hub, token: null, tokenId: null };
        if (hub.id) await saveHub(hub);
        this.hub = hub;
        this.token = null;
        this.authHeader = null;
      }
      throw err;
    }
    const oldKept = await finishReplace(r, replace);
    const hub = { ...this.hub, username: r.username, ...loginFields(r) };
    if (hub.id) await saveHub(hub);
    this.hub = hub;
    this.token = r.token || null;
    this.authHeader = this.token ? `Bearer ${this.token}` : null;
    this.connectWebSocket(true);
    return { ok: true, username: r.username, role: r.role || 'admin', auth_off: Boolean(r.authOff), old_token_kept: oldKept };
  }

  // Returns { revoked }: false when the Hub could not delete the token (it then stays valid on
  // the Hub until an admin deletes it in the token list)
  async logoutApp() {
    const revoked = !this.hub.token || await revokeAppToken(this.baseUrl, this.hub);
    const hub = { ...this.hub, token: null, tokenId: null };
    if (hub.id) await saveHub(hub);
    this.hub = hub;
    this.token = null;
    this.authHeader = null;
    this.connectWebSocket(true);
    return { revoked };
  }

  async logout() {
    if (this.isNativeApp && this.hub && this.hub.host) return this.logoutApp();
    try {
      if (this.token) {
        await this.request('/api/auth/logout', { method: 'POST' });
      }
    } catch (e) {
      /* ignore */
    }
    this.token = null;
    this.authHeader = null;
    if (typeof localStorage !== 'undefined') {
      localStorage.removeItem('harmony_auth_token');
      localStorage.removeItem('harmony_auth_user');
      localStorage.removeItem('harmony_auth_role');
    }
    this.connectWebSocket(true);
  }

  async getTokens() {
    return this.request('/api/auth/tokens');
  }

  async createToken(name, role = 'admin') {
    return this.request('/api/auth/tokens', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name, role })
    });
  }

  async deleteToken(id) {
    return this.request(`/api/auth/tokens?id=${encodeURIComponent(id)}`, {
      method: 'DELETE'
    });
  }

  // The ways to log in besides a password (docs/API.md 11.7): [{id, label, login_url}]
  async getAuthProviders() {
    return this.request('/api/auth/providers', { timeout: 4000 });
  }

  async getOidcConfig() {
    return this.request('/api/auth/oidc/config');
  }

  async saveOidcConfig(settings) {
    return this.request('/api/auth/oidc/config', {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(settings)
    });
  }

  // The one-time code the Hub put in the address after the provider's login, traded for a
  // session token; kept like the token of a password login
  async loginOidcHandoff(code) {
    const res = await fetch(this.baseUrl ? `${this.baseUrl}/api/auth/oidc/handoff` : '/api/auth/oidc/handoff', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ code })
    });
    const data = await res.json();
    if (!res.ok || !data.ok) {
      throw new Error(data.error || t('oidc_error_handoff'));
    }
    this.token = data.access_token;
    this.authHeader = `Bearer ${this.token}`;
    if (typeof localStorage !== 'undefined') {
      localStorage.setItem('harmony_auth_token', this.token);
      localStorage.setItem('harmony_auth_user', data.username);
      localStorage.setItem('harmony_auth_role', data.role || 'user');
    }
    this.connectWebSocket(true);
    return data;
  }

  async getPlugins() {
    return this.request('/api/plugins');
  }

  // The Hub fetches every repository (20 s each at most); refresh skips its 10 minute cache
  async getPluginMarketplace(forceReload = false) {
    return this.request(`/api/plugins/marketplace${forceReload ? '?refresh=1' : ''}`, { timeout: 60000 });
  }

  async getPluginRepositories() {
    return this.request('/api/plugins/repositories');
  }

  async updatePluginRepositories(action, url) {
    return this.postJson('/api/plugins/repositories', { action, url });
  }

  // An install downloads for up to 120 s on the Hub. An upload needs the archive's SHA-256, or
  // isDev for a local build.
  async installPlugin(urlOrBase64, isDev = false, sha256 = '') {
    const opts = { timeout: 130000 };
    if (typeof urlOrBase64 === 'string' && urlOrBase64.startsWith('http')) {
      return this.postJson('/api/plugins/install', { url: urlOrBase64, dev: !!isDev }, opts);
    }
    const body = { archive_base64: urlOrBase64 };
    if (sha256) body.sha256 = sha256;
    if (isDev) body.dev = true;
    return this.postJson('/api/plugins/install', body, opts);
  }

  async pullPlugin(id) {
    return this.postJson('/api/plugins/pull', { id }, { timeout: 130000 });
  }

  async pluginAction(id, action) {
    return this.postJson('/api/plugins/action', { id, action });
  }

  async uninstallPlugin(id) {
    return this.postJson('/api/plugins/uninstall', { id });
  }

  // The Hub waits up to 15 s for the plugin's answer. No port: the plugin knows its own.
  async pairPlugin(id, action, host, pin = '') {
    return this.postJson('/api/plugins/pair', { id, action, host, pin }, { timeout: 20000 });
  }
}
