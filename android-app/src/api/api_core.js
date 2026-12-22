import { hubFetch } from '../hub_http.js';
// Error texts are translated; code that needs the kind of error reads err.status, not the text.
import { t, tf } from '../i18n.js';

export class HarmonyClientCore {
  constructor(hub) {
    this.wsPendingReqs = new Map();
    this.wsMsgSeq = 1;
    this.onWsMessage = null;
    this.onWsStatus = null;
    this.updateHub(hub);
  }

  updateHub(hub) {
    const prevWsUrl = this.wsUrl;
    const prevToken = this.token;
    this.hub = hub || {};
    const isBrowser = (typeof window !== 'undefined' && window.location && window.location.host);
    if (isBrowser && (!window.Capacitor || !window.Capacitor.isNativePlatform())) {
      this.baseUrl = '';
      this.wsUrl = `${window.location.protocol === 'https:' ? 'wss:' : 'ws:'}//${window.location.host}/`;
    } else {
      const host = this.hub.host;
      if (host) {
        const port = this.hub.port || 8089;
        this.baseUrl = `http://${host}:${port}`;
        this.wsUrl = `ws://${host}:${this.hub.wsPort || port}/`;
      } else {
        this.baseUrl = '';
        this.wsUrl = '';
      }
    }

    // The app keeps its token in the Hub profile (one per Hub); the browser keeps its session
    // token in localStorage.
    this.isNativeApp = Boolean(typeof window !== 'undefined' && window.Capacitor &&
      typeof window.Capacitor.isNativePlatform === 'function' && window.Capacitor.isNativePlatform());
    const savedToken = (!this.isNativeApp && typeof localStorage !== 'undefined') ? localStorage.getItem('harmony_auth_token') : null;
    this.token = this.hub.token || savedToken || null;

    if (this.token) {
      this.authHeader = this.token.startsWith('Bearer ') ? this.token : `Bearer ${this.token}`;
    } else if (!this.isNativeApp && this.hub.username && this.hub.password) {
      // the app never sends a password with its requests: it logs in once (app_token.js)
      this.authHeader = `Basic ${btoa(`${this.hub.username}:${this.hub.password}`)}`;
    } else {
      this.authHeader = null;
    }

    const hubChanged = prevWsUrl !== this.wsUrl;
    const wsTargetChanged = hubChanged || prevToken !== this.token;
    if (hubChanged || !this.wsUrl) this.disconnectWebSocket(hubChanged);
    if (this.wsUrl && (wsTargetChanged || !this.ws || this.ws.readyState >= 2)) {
      this.connectWebSocket(true);
    }
  }

  connectWebSocket(force = false) {
    if (!this.wsUrl) return;

    if (!force && this.ws && (this.ws.readyState === WebSocket.OPEN || this.ws.readyState === WebSocket.CONNECTING)) {
      return;
    }
    this.disconnectWebSocket();

    try {
      let finalWsUrl = this.wsUrl;
      if (this.token) {
        const cleanToken = this.token.replace(/^Bearer\s+/i, '');
        const sep = finalWsUrl.includes('?') ? '&' : '?';
        finalWsUrl = `${finalWsUrl}${sep}token=${encodeURIComponent(cleanToken)}`;
      }
      this.ws = new WebSocket(finalWsUrl);
      this.ws.onopen = () => {
        if (this.onWsStatus) this.onWsStatus(true);
      };
      this.ws.onmessage = (event) => {
        try {
          const data = JSON.parse(event.data);
          if (data && data.msgId && this.wsPendingReqs.has(data.msgId)) {
            const pending = this.wsPendingReqs.get(data.msgId);
            this.wsPendingReqs.delete(data.msgId);
            pending.resolve(data);
          }
          if (data && this.onWsMessage) {
            this.onWsMessage(data);
          }
        } catch (err) {
          /* Malformed WS frame ignored */
        }
      };
      this.ws.onerror = () => {
        if (this.onWsStatus) this.onWsStatus(false);
      };
      this.ws.onclose = () => {
        if (this.onWsStatus) this.onWsStatus(false);
        this.scheduleWsReconnect();
      };
    } catch (err) {
      if (this.onWsStatus) this.onWsStatus(false);
      this.scheduleWsReconnect();
    }
  }

  scheduleWsReconnect() {
    if (this.wsReconnectTimer) clearTimeout(this.wsReconnectTimer);
    this.wsReconnectTimer = setTimeout(() => {
      this.connectWebSocket();
    }, 3000);
  }

  /* hubChanged: the client now talks to another Hub. The requests still waiting are refused with
     err.hubChanged, and their callers must not send them again over HTTP: that would reach the
     new Hub. */
  disconnectWebSocket(hubChanged = false) {
    if (this.wsReconnectTimer) {
      clearTimeout(this.wsReconnectTimer);
      this.wsReconnectTimer = null;
    }
    if (this.ws) {
      try {
        this.ws.onopen = null;
        this.ws.onmessage = null;
        this.ws.onclose = null;
        this.ws.onerror = null;
        this.ws.close();
      } catch (err) {
        /* Socket close error ignored */
      }
      this.ws = null;
    }
    for (const pending of this.wsPendingReqs.values()) {
      const err = new Error(hubChanged ? 'Hub changed before the answer' : 'WS disconnected');
      err.hubChanged = hubChanged;
      pending.reject(err);
    }
    this.wsPendingReqs.clear();
  }

  getHeaders(extra = {}) {
    const headers = { ...extra };
    if (this.authHeader) {
      headers['Authorization'] = this.authHeader;
    }
    return headers;
  }

  buildUrl(path) {
    return this.baseUrl ? `${this.baseUrl}${path}` : path;
  }

  async request(path, options = {}) {
    const url = this.buildUrl(path);
    const opts = {
      ...options,
      headers: this.getHeaders(options.headers || {})
    };

    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), options.timeout || 12000);
    opts.signal = controller.signal;

    try {
      const res = await hubFetch(url, opts);
      clearTimeout(timeout);
      if (res.status === 401) {
        if (typeof window !== 'undefined' && window.dispatchEvent) {
          window.dispatchEvent(new CustomEvent('harmony:unauthorized'));
        }
        const authErr = new Error(t('auth_failed_check_credentials'));
        authErr.status = 401;
        throw authErr;
      }
      const text = await res.text();
      let j;
      try {
        j = JSON.parse(text);
      } catch (err) {
        /* Non-JSON response body */
        j = null;
      }

      if (!res.ok) {
        let errMsg = null;
        if (j && (j.error || j.message || j.reply)) {
          errMsg = j.error || j.message || j.reply;
        } else if (text && text.length < 200 && !text.includes('<!DOCTYPE')) {
          errMsg = text;
        }
        if (!errMsg) {
          errMsg = res.status === 409 ? t('activity_switch_in_progress') : tf('hub_returned_http', { status: res.status });
        }
        // the reply stays readable for a caller that shows more than the message (lists of a 409)
        const httpErr = new Error(errMsg);
        httpErr.status = res.status;
        httpErr.data = j;
        throw httpErr;
      }

      return j !== null ? j : text;
    } catch (err) {
      clearTimeout(timeout);
      if (err.name === 'AbortError') {
        const toErr = new Error(t('conn_timed_out_check_ip'));
        toErr.timeout = true;
        throw toErr;
      }
      throw err;
    }
  }

  async postForm(path, data = {}, extraOpts = {}) {
    const params = new URLSearchParams();
    for (const [k, v] of Object.entries(data)) {
      if (v !== undefined && v !== null) {
        params.append(k, String(v));
      }
    }
    return this.request(path, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/x-www-form-urlencoded',
        'Accept': 'application/json, text/plain, */*',
        'X-Requested-With': 'XMLHttpRequest'
      },
      body: params.toString(),
      ...extraOpts
    });
  }

  async postJson(path, data = {}, extraOpts = {}) {
    return this.request(path, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        'Accept': 'application/json, text/plain, */*',
        'X-Requested-With': 'XMLHttpRequest'
      },
      body: JSON.stringify(data),
      ...extraOpts
    });
  }

  async testConnection() {
    try {
      if (!this.baseUrl && !this.hub.host) {
        return { ok: false, error: t('hub_not_configured') };
      }
      const data = await this.getHealth();
      return { ok: true, data };
    } catch (err) {
      /* Health probe failed, fall back to /api/status */
      try {
        const data = await this.request('/api/status', { timeout: 3000 });
        return { ok: true, data };
      } catch (innerErr) {
        // status: a 401 is recognised by its code, not by the (translated) text
        return { ok: false, error: innerErr.message, status: innerErr.status };
      }
    }
  }

  static async checkHubHealth(host, port = 8089, timeout = 1500) {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeout);
    try {
      const res = await hubFetch(`http://${host}:${port}/health`, {
        timeout, method: 'GET',
        signal: controller.signal,
        headers: { 'Accept': 'application/json, text/plain, */*' }
      });
      clearTimeout(timer);
      if (!res.ok) return { ok: false };
      const data = await res.json().catch(() => null);
      if (data && (data.service === 'hub_daemon' || data.status === 'ok')) {
        return { ok: true, data };
      }
      return { ok: res.status === 200, data };
    } catch (err) {
      clearTimeout(timer);
      return { ok: false };
    }
  }

  static async fetchHubName(host, port = 8089, timeout = 2000) {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), timeout);
    try {
      const res = await hubFetch(`http://${host}:${port}/api/status`, {
        timeout, method: 'GET',
        signal: controller.signal,
        headers: { 'Accept': 'application/json' }
      });
      clearTimeout(timer);
      if (res.ok) {
        const data = await res.json().catch(() => null);
        if (data && data.hub_name) return data.hub_name;
      }
    } catch {
      clearTimeout(timer);
    }
    return `Harmony Hub (${host})`;
  }

  isWsConnected() {
    return Boolean(this.ws && this.ws.readyState === WebSocket.OPEN);
  }

  sendWs(data) {
    if (!this.isWsConnected()) return false;
    try {
      this.ws.send(JSON.stringify(data));
      return true;
    } catch (err) {
      return false;
    }
  }

  nextWsMsgId() {
    this.wsMsgSeq = this.wsMsgSeq >= 0x7FFFFFFF ? 1 : this.wsMsgSeq + 1;
    return this.wsMsgSeq;
  }

  sendWsCommand(action, payload = {}) {
    return new Promise((resolve, reject) => {
      if (!this.isWsConnected()) {
        return reject(new Error('WS offline'));
      }
      const msgId = this.nextWsMsgId();
      /* Every error after the frame went out carries wsSent: the Hub may have got the request
         (no answer in time, or the connection closed before the answer), so a caller that would
         send it again over HTTP could run it twice. 'WS offline' and a send that threw have no
         wsSent: the Hub never got the request. */
      const timer = setTimeout(() => {
        this.wsPendingReqs.delete(msgId);
        const err = new Error('WS timeout');
        err.wsSent = true;
        reject(err);
      }, 4000);
      this.wsPendingReqs.set(msgId, {
        resolve: (res) => {
          clearTimeout(timer);
          if (res && res.ok === false) {
            // the Hub got the request and refused it, or it failed there: hubAnswered tells a
            // caller not to send it again over HTTP (that could run it twice)
            const err = new Error(res.error || 'WS command failed');
            err.hubAnswered = true;
            err.wsSent = true;
            if (res.code !== undefined) err.code = res.code;
            reject(err);
          } else {
            resolve(res);
          }
        },
        reject: (err) => {
          clearTimeout(timer);
          if (err && typeof err === 'object') err.wsSent = true;
          reject(err);
        }
      });
      try {
        this.ws.send(JSON.stringify({ ...payload, action, msgId }));
      } catch (err) {
        clearTimeout(timer);
        this.wsPendingReqs.delete(msgId);
        reject(err);
      }
    });
  }

  async ping(timeout = 3000) {
    return new Promise((resolve, reject) => {
      if (!this.isWsConnected()) {
        return reject(new Error('WS offline'));
      }
      const msgId = this.nextWsMsgId();
      const timer = setTimeout(() => {
        this.wsPendingReqs.delete(msgId);
        reject(new Error('Ping timeout'));
      }, timeout);
      this.wsPendingReqs.set(msgId, {
        resolve: (res) => {
          clearTimeout(timer);
          resolve(res);
        },
        reject: (err) => {
          clearTimeout(timer);
          reject(err);
        }
      });
      try {
        this.ws.send(JSON.stringify({ action: 'ping', msgId }));
      } catch (err) {
        clearTimeout(timer);
        this.wsPendingReqs.delete(msgId);
        reject(err);
      }
    });
  }

}
