import { HarmonyClientCore } from './api_core.js';
import { t, tf } from '../i18n.js';
import { deviceInputs } from '../app/device_inputs.js';
import { isIfStep, stepContract } from '../app/step_contract.js';

const sleep = ms => new Promise(r => setTimeout(r, ms));

// Test Live answers once the Hub has sent every step: the client waits for their delays (the Hub
// waits at most 3 s per step) and holds (at most 10 s) on top of the usual 12 s
export function testSequenceTimeoutMs(steps) {
  let ms = 12000;
  try {
    const arr = Array.isArray(steps) ? steps : JSON.parse(String(steps));
    if (Array.isArray(arr)) {
      for (const s of arr) {
        ms += 100 + Math.min(Math.max(Number(s && s.delay) || 0, 0), 3000) +
          Math.min(Math.max(Number(s && s.hold) || 0, 0), 10000);
      }
    }
  } catch (_) { /* not JSON: the usual timeout */ }
  return ms;
}

// One step per line: TEXT <words>, KEY <name>, WAIT <ms> (0..10000). Blank lines and lines
// starting with # are skipped; anything else is an error naming the line.
export function parseBtScript(script) {
  const steps = [];
  String(script || '').split(/\r?\n/).forEach((raw, idx) => {
    const line = raw.trim();
    if (!line || line.startsWith('#')) return;
    const m = line.match(/^(TEXT|KEY|WAIT)(?:\s+(.*))?$/i);
    const op = m ? m[1].toUpperCase() : '';
    const arg = m && m[2] ? m[2].trim() : '';
    if (!m || !arg) throw new Error(tf('bt_script_line_bad', { line: idx + 1 }));
    if (op === 'WAIT') {
      const ms = Number(arg);
      if (!Number.isInteger(ms) || ms < 0 || ms > 10000) throw new Error(tf('bt_script_wait_range', { line: idx + 1 }));
      steps.push({ op, ms });
    } else {
      steps.push({ op, arg: op === 'TEXT' ? m[2] : arg });
    }
  });
  if (!steps.length) throw new Error(t('bt_script_no_steps'));
  return steps;
}

export class HarmonyClientActivitiesDevices extends HarmonyClientCore {

  /* Core Inventory & Activities */
  async getInventory() {
    const data = await this.request('/api/inventory');
    if (!data) return { devices: [] };
    const rawDevs = data.devices || (Array.isArray(data) ? data : []);
    const normalized = rawDevs.map(dev => {
      const rawCmds = dev.commands || [];
      const rawType = dev.type || '';
      const isPluginDev = !!dev.plugin || rawType.startsWith('plugin:') || !!dev.config;
      const cleanType = isPluginDev ? rawType : rawType === 'BT' ? 'BT' : rawType === 'MQTT' ? 'MQTT' : (rawType || 'IR');
      const isBt = cleanType === 'BT';
      const isMqtt = cleanType === 'MQTT';
      // HTTP(S) and TCP devices (payload/source/net_device.h): no IR port or repeats
      const isNet = !isPluginDev && (cleanType === 'HTTP' || cleanType === 'TCP');
      // Combined devices: a transport per command, HTTP/TCP connections in "http" / "tcp"
      // the Hub matches the type without case (device_is_combined in net_device.h)
      const isCombined = String(rawType || '').toLowerCase() === 'combined';
      const hostAddr = dev.bdaddr || dev.btHost || '';

      return {
        id: String(dev.id || ''),
        name: dev.name || 'Device',
        type: cleanType,
        manufacturer: dev.manufacturer || '',
        model: dev.model || '',
        controlPort: dev.controlPort !== undefined ? Number(dev.controlPort) : 7,
        icon: dev.icon || '',
        interDeviceDelay: dev.interDeviceDelay !== undefined ? Number(dev.interDeviceDelay) : 500,
        interKeyDelay: dev.interKeyDelay !== undefined ? Number(dev.interKeyDelay) : 100,
        holdInterKeyDelay: dev.holdInterKeyDelay !== undefined ? Number(dev.holdInterKeyDelay) : 200,
        defaultInterDeviceDelay: dev.defaultInterDeviceDelay !== undefined ? Number(dev.defaultInterDeviceDelay) : 500,
        powerOnDelay: dev.powerOnDelay !== undefined ? Number(dev.powerOnDelay) : 1500,
        // frames an IR press sends after the first; undefined when the device has none (the Hub uses 3)
        pressMinRepeats: dev.pressMinRepeats !== undefined && dev.pressMinRepeats !== null ? Number(dev.pressMinRepeats) : undefined,
        isPowerAlwaysOn: Boolean(dev.isPowerAlwaysOn),
        hideOnRemote: Boolean(dev.hideOnRemote),
        hideInDevicesTab: Boolean(dev.hideInDevicesTab),
        bdaddr: hostAddr,
        btHost: hostAddr,
        btAutoReconnect: dev.btAutoReconnect !== undefined ? Number(dev.btAutoReconnect) : 1,
        btReconnectDurationSec: dev.btReconnectDurationSec !== undefined ? Number(dev.btReconnectDurationSec) : 0,
        btReconnectDelaySec: dev.btReconnectDelaySec !== undefined ? Number(dev.btReconnectDelaySec) : -1,
        btTriggerDeviceId: dev.btTriggerDeviceId || '',
        btTriggerCommandName: dev.btTriggerCommandName || '',
        powerOnSequence: dev.powerOnSequence || [],
        powerOffSequence: dev.powerOffSequence || [],
        // the device's inputs (a name and the command that selects it); a Home Assistant
        // device's come from its input select and are not edited here
        inputs: deviceInputs(dev),
        homeAssistant: rawType === 'HomeAssistant' && Boolean(dev.ha && dev.ha.key),
        isBt: isBt,
        mqttEnabled: (isPluginDev || isBt) ? false : (isMqtt || !!dev.mqttEnabled),
        mqttTopic: dev.mqttTopic || '{base_topic}/button/{device}/{command}',
        mqttPulseMs: Number(dev.mqttPulseMs !== undefined ? dev.mqttPulseMs : 1000),
        plugin: dev.plugin || '',
        config: dev.config || null,
        isNet,
        netHost: dev.netHost || '',
        netPort: dev.netPort !== undefined ? Number(dev.netPort) : 0,
        netTls: Boolean(dev.netTls),
        netTlsVerify: dev.netTlsVerify || 'verify',
        netTimeoutMs: dev.netTimeoutMs !== undefined ? Number(dev.netTimeoutMs) : 3000,
        httpHeaders: Array.isArray(dev.httpHeaders) ? dev.httpHeaders : [],
        httpAuthType: dev.httpAuthType || 'none',
        httpUser: dev.httpUser || '',
        hasHttpPassword: Boolean(dev.hasHttpPassword),
        hasHttpToken: Boolean(dev.hasHttpToken),
        ...(isCombined ? {
          transports: Array.isArray(dev.transports) && dev.transports.length ? dev.transports : ['ir'],
          plugins: (dev.plugins && typeof dev.plugins === 'object') ? dev.plugins : (dev.plugin ? { [dev.plugin]: dev.config || {} } : {}),
          http: dev.http || null,
          tcp: dev.tcp || null,
          mqttEnabled: false
        } : {}),
        commands: rawCmds.map((c, idx) => {
          if (typeof c === 'string') return { name: c, keyCode: '', raw: '' };
          const kCode = c.keyCode || '';
          const rawStr = c.raw || '';
          const isBtCmd = isBt || kCode.startsWith('HID:') || rawStr.startsWith('HID:');
          const isMqttCmd = isMqtt || kCode.startsWith('G:MQTT') || rawStr.startsWith('G:MQTT');
          const cmdObj = {
            name: c.name || '',
            id: c.id !== undefined ? c.id : idx,
            keyCode: kCode,
            raw: rawStr
          };
          if (isCombined) cmdObj.transport = c.transport || (dev.transports || ['ir'])[0];
          const cmdNet = isCombined ? (cmdObj.transport === 'http' || cmdObj.transport === 'tcp') : isNet;
          if (cmdNet) {
            for (const k of ['httpMethod', 'httpPath', 'httpBody', 'httpContentType', 'httpHeaders', 'tcpPayload', 'tcpFormat']) {
              if (c[k] !== undefined) cmdObj[k] = c[k];
            }
          } else if (isCombined ? cmdObj.transport === 'ir' : (!isBtCmd && !isMqttCmd)) {
            cmdObj.repeats = c.repeats !== undefined ? c.repeats : 3;
            // The command's own port only (none: it follows the device's controlPort)
            if (c.port !== undefined) cmdObj.port = c.port;
          }
          if (c.isMacro) cmdObj.isMacro = true;
          // a command's own plugin, when the Hub stores one (most plugin commands carry it in
          // their code instead, PLUGIN:<id>:...)
          if (c.plugin) cmdObj.plugin = c.plugin;
          return cmdObj;
        })
      };
    });
    return { devices: normalized };
  }

  async getActivities(options = {}) {
    const [data, status] = await Promise.all([
      this.request('/api/activities', options),
      this.request('/api/status', options).catch(() => null)
    ]);
    if (!data) return { activities: [], currentId: '-1', currentName: 'PowerOff' };
    const rawActs = data.activities || (Array.isArray(data) ? data : []);
    const normalized = rawActs.map(a => {
      const normStart = (a.startSequence || []).map((s, idx) => (isIfStep(s) ? s : {
        id: s.id !== undefined ? s.id : idx,
        type: s.type || 'Command',
        deviceId: String(s.deviceId || '0'),
        command: s.command || '',
        delay: Number(s.delay !== undefined ? s.delay : 0),
        ...(Number(s.hold) > 0 ? { hold: Number(s.hold) } : {}),
        ...stepContract(s),
        order: s.order !== undefined ? s.order : idx
      }));
      const normStop = (a.stopSequence || []).map((s, idx) => (isIfStep(s) ? s : {
        id: s.id !== undefined ? s.id : idx,
        type: s.type || 'Command',
        deviceId: String(s.deviceId || '0'),
        command: s.command || '',
        delay: Number(s.delay !== undefined ? s.delay : 0),
        ...(Number(s.hold) > 0 ? { hold: Number(s.hold) } : {}),
        ...stepContract(s),
        order: s.order !== undefined ? s.order : idx
      }));
      const devIds = Array.isArray(a.deviceIds) ? a.deviceIds.map(String).filter(Boolean) : [];

      return {
        ...a,
        id: String(a.id || ''),
        name: a.name || 'Activity',
        type: a.type || '',
        icon: a.icon || '',
        order: Number(a.order || 0),
        isDefault: Boolean(a.isDefault),
        deviceIds: devIds,
        startSequence: normStart,
        stopSequence: normStop
      };
    });
    const curId = String((status && (status.activity || status.currentId)) || data.currentId || data.activityId || '-1');
    const curAct = normalized.find(a => String(a.id) === curId);
    return {
      activities: normalized,
      currentId: curId,
      currentName: curAct ? curAct.name : (curId === '-1' ? 'PowerOff' : curId)
    };
  }

  async startActivity(activityId) {
    if (this.isWsConnected()) {
      try {
        const j = await this.sendWsCommand('start_activity', { id: String(activityId) });
        if (j.error && !j.ok) {
          throw new Error(j.error);
        }
        return j;
      } catch (err) {
        if (err.hubChanged) throw err; // not again over HTTP: that is the new Hub
        if (err.message && (err.message.includes('busy') || err.message.includes('Interlock'))) {
          throw err;
        }
      }
    }
    return this.postJson('/api/activity-start', { id: String(activityId) });
  }

  async stopActivity() {
    if (this.isWsConnected()) {
      try {
        const j = await this.sendWsCommand('stop_activity', {});
        if (j.error && !j.ok) {
          throw new Error(j.error);
        }
        return j;
      } catch (err) {
        if (err.hubChanged) throw err; // not again over HTTP: that is the new Hub
        if (err.message && (err.message.includes('busy') || err.message.includes('Interlock'))) {
          throw err;
        }
      }
    }
    return this.postJson('/api/activity-stop', {});
  }

  /* Activity sleep timer (issue #338): the state, a start (minutes 1..240) or a cancel (0) */
  async getSleepTimer() {
    return this.request('/api/sleep-timer');
  }

  async setSleepTimer(minutes) {
    return this.postJson('/api/sleep-timer', { minutes: Number(minutes) || 0 });
  }

  async cancelActivity() {
    if (this.isWsConnected()) {
      try {
        const j = await this.sendWsCommand('cancel_activity', {});
        if (j.ok) return j;
      } catch (err) {
        if (err.hubChanged) throw err; // not again over HTTP: that is the new Hub
      }
    }
    return this.postJson('/api/activity-cancel', {});
  }

  async saveActivity(data) {
    return this.postJson('/api/activity-save', data);
  }

  async deleteActivity(id) {
    return this.postJson('/api/activity-delete', { id: String(id) });
  }

  async testActivitySequence(steps) {
    // JSON text: the Hub reads a sequence sent as text as JSON when it starts with [
    const text = typeof steps === 'string' ? steps : JSON.stringify(steps);
    return this.postJson('/api/activity-test-sequence', { steps: text },
      { timeout: testSequenceTimeoutMs(steps) });
  }

  /* Device Control & Commands */
  async getDeviceCommands(deviceId) {
    if (!deviceId) return [];
    try {
      const res = await this.request(`/api/device-commands?deviceId=${encodeURIComponent(deviceId)}`);
      return Array.isArray(res) ? res : (res.commands || []);
    } catch (err) {
      console.warn(`Failed to fetch commands for device ${deviceId}:`, err);
      return [];
    }
  }

  /* action: 'tap' (default, a full keystroke), or 'press' / 'hold' / 'release' from a button
     that is held down. A 'press' must be followed by a 'release': a Bluetooth device keeps
     the key down until then. opts.live: a person's press on a remote view; the Hub drops it
     when it would go out late instead of sending it late. */
  async sendCommand(deviceId, command, action = 'tap', opts = {}) {
    const extra = {};
    if (opts && opts.live) extra.live = true;
    if (opts && opts.commandId) extra.commandId = String(opts.commandId);
    if (opts && opts.transport) extra.transport = String(opts.transport);
    if (opts && opts.plugin) extra.plugin = String(opts.plugin);
    // the fixed value of a Home Assistant slider or select binding (docs/API.md 12.4), as it is
    if (opts && opts.value !== undefined && opts.value !== null) extra.value = opts.value;
    if (this.isWsConnected()) {
      try {
        const res = await this.sendWsCommand('send_command', {
          deviceId: String(deviceId),
          command: String(command),
          cmdAction: String(action),
          ...extra
        });
        if (res && res.ok === false) {
          const err = new Error(res.error || 'WS send_command failed');
          err.hubAnswered = true;
          throw err;
        }
        return { ok: true, ws: true };
      } catch (err) {
        if (err.hubChanged) throw err; // not again over HTTP: that is the new Hub
        /* Again over HTTP only when the WebSocket frame never went out (no connection, or the
           send threw), or for a Hub without send_command ("Unknown action"). Once it went out
           the Hub may have got it: an answer with an error (a refusal, Home Assistant's own
           error, 502 or 504), no answer within 4 s, or a connection closed before the answer.
           Sending it again then could run a toggle or a script twice; waiting for Home
           Assistant's result makes that window longer. A release without an answer is the
           exception: sent twice it does nothing more, lost it can leave a key held down. */
        const unknownAction = Boolean(err?.message?.includes('Unknown action'));
        const lostRelease = String(action) === 'release' && !err.hubAnswered;
        if (!unknownAction && !lostRelease && (err.wsSent || err.hubAnswered)) throw err;
      }
    }
    return this.postJson('/api/ir-send', {
      deviceId: String(deviceId),
      command: String(command),
      action: String(action),
      ...extra
    });
  }

  async sendDeviceCommand(deviceId, command) {
    return this.sendCommand(deviceId, command);
  }

  async sendBtKey(code, action = 'tap', target = '') {
    if (!code) return { ok: false };
    if (this.sendWs({ action: 'bt_key', key: String(code), keyAction: String(action), target: String(target) })) {
      return { ok: true, ws: true };
    }
    return this.postJson('/api/bt-key', {
      key: String(code),
      code: String(code),
      action: String(action),
      target: String(target)
    });
  }

  async sendBtText(text, target = '') {
    if (this.sendWs({ action: 'bt_text', text: String(text), target: String(target) })) {
      return { ok: true, ws: true };
    }
    return this.postJson('/api/bt-text', { text: String(text), target: String(target) });
  }

  async sendBtMouse({ dx = 0, dy = 0, buttons = 0, wheel = 0, action = '', button = '', target = '' } = {}) {
    const payload = {
      action: 'bt_mouse',
      dx: Number(dx) || 0,
      dy: Number(dy) || 0,
      buttons: Number(buttons) || 0,
      wheel: Number(wheel) || 0,
      mouseAction: String(action || ''),
      button: String(button || ''),
      target: String(target || '')
    };
    if (this.sendWs(payload)) {
      return { ok: true, ws: true };
    }
    return this.postJson('/api/bt-mouse', payload);
  }

  // Macro script (TEXT words, KEY name, WAIT ms, one per line), run from here: the Hub has no
  // script route, so each step goes out as a Bluetooth key or text like the keyboard page sends.
  // The whole script is checked before the first step is sent.
  async runBtScript(script, delay = 35, target = '') {
    const steps = parseBtScript(script);
    const gap = Math.min(Math.max(Number(delay) || 0, 0), 10000);
    for (let i = 0; i < steps.length; i++) {
      const s = steps[i];
      if (s.op === 'WAIT') await sleep(s.ms);
      else if (s.op === 'KEY') await this.sendBtKey(s.arg, 'tap', target);
      else await this.sendBtText(s.arg, target);
      if (i < steps.length - 1 && gap) await sleep(gap);
    }
    return { ok: true, steps: steps.length };
  }

  async saveBtCommand(deviceId, name, script) {
    return this.postForm('/bt/command', { deviceId, name, script });
  }

  async deleteBtCommand(deviceId, command) {
    return this.postForm('/bt/delete-command', { deviceId, command });
  }

  async getBtStatus() {
    return this.request('/api/bt-status');
  }

  /* profile: 'keyboard' (default) or 'ps3' (the Hub pairs as the PS3's BD Remote Control);
     pages: what a keyboard host gets, of 'keyboard', 'media', 'mouse' (omitted: every page) */
  async setBtPairing(enable, name = '', targetDev = '', profile = 'keyboard', pages = null) {
    const body = {
      enable: enable ? 1 : 0,
      name: name || 'Harmony Keyboard',
      targetDev: targetDev || '',
      profile: profile || 'keyboard'
    };
    if (Array.isArray(pages) && profile !== 'ps3') body.pages = pages;
    return this.postJson('/api/bt-pairing', body);
  }

  /* The code a host shows while it pairs (bt-status pin.state "waiting"), or cancel it */
  async sendBtPairingPin(pin) {
    return this.postJson('/api/bt-pairing-pin', { pin: String(pin || '') });
  }

  async cancelBtPairingPin() {
    return this.postJson('/api/bt-pairing-pin', { cancel: true });
  }

  /* pages (optional): what this keyboard host gets from now on (see setBtPairing) */
  async connectBt(bdaddr, pages = null) {
    const body = { bdaddr };
    if (Array.isArray(pages)) body.pages = pages;
    return this.postJson('/api/bt-connect', body);
  }

  async disconnectBt(bdaddr = '') {
    return this.postJson('/api/bt-disconnect', { bdaddr: bdaddr || '' });
  }

  // Remove a paired host: its link key, its link and the devices' links to it (admin)
  async forgetBtHost(addr) {
    return this.postJson('/api/bt-forget-host', { addr: String(addr || '') });
  }

  async linkBtDevice(bdaddr, deviceId) {
    return this.postJson('/api/bt-link-device', { bdaddr, deviceId });
  }

  async reconnectBt(target = '', duration = 30, delay = 0) {
    return this.postJson('/api/bt/reconnect', { target, duration, delay });
  }
}
