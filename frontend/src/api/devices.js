// Devices and IR API methods for Harmony Hub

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

export function createDevicesApi(client) {
  return {
    async getInventory() {
      const data = await client.request('/api/inventory');
      if (!data) return { devices: [] };
      const rawDevs = data.devices || (Array.isArray(data) ? data : []);
      const normalized = rawDevs.map((dev) => {
        const rawCmds = dev.commands || [];
        // A plugin device keeps what makes it one: its plugin id and its config
        const plugId = typeof dev.plugin === 'string' && dev.plugin
          ? dev.plugin
          : (typeof dev.type === 'string' && dev.type.startsWith('plugin:') ? dev.type.slice(7) : '');
        // HTTP and TCP devices (payload/source/net_device.h) keep their type: as 'IR' a save
        // from this UI turned them into infrared devices
        const isNet = !plugId && (dev.type === 'HTTP' || dev.type === 'TCP');
        const cleanType = plugId ? `plugin:${plugId}` : (isNet ? dev.type : (dev.type === 'BT' ? 'BT' : (dev.type === 'MQTT' ? 'MQTT' : 'IR')));
        const isBt = cleanType === 'BT';
        const isMqtt = cleanType === 'MQTT';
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
          isBt,
          plugin: plugId || undefined,
          config: plugId && dev.config && typeof dev.config === 'object' ? dev.config : undefined,
          mqttEnabled: isMqtt || !!dev.mqttEnabled,
          mqttTopic: dev.mqttTopic || '{base_topic}/button/{device}/{command}',
          mqttPulseMs: Number(dev.mqttPulseMs !== undefined ? dev.mqttPulseMs : 1000),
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
            if (!isBtCmd && !isMqttCmd && !isNet) {
              cmdObj.repeats = c.repeats !== undefined ? c.repeats : 3;
              // The command's own port only (none: it follows the device's controlPort)
              if (c.port !== undefined) cmdObj.port = c.port;
            }
            if (c.isMacro) cmdObj.isMacro = true;
            return cmdObj;
          })
        };
      });
      return { devices: normalized };
    },

    async getDeviceCommands(deviceId) {
      if (!deviceId) return [];
      try {
        const res = await client.request(`/api/device-commands?deviceId=${encodeURIComponent(deviceId)}`);
        return Array.isArray(res) ? res : (res.commands || []);
      } catch (err) {
        console.warn(`Failed to fetch commands for device ${deviceId}:`, err);
        return [];
      }
    },

    /* action: 'tap' (default, a full keystroke), or 'press' / 'hold' / 'release' for a key
       that is held down. A 'press' must be followed by a 'release': a Bluetooth device keeps
       the key down until then. opts.live: a person's press on the remote view; the Hub drops
       it when it would go out late instead of sending it late. */
    async sendCommand(deviceId, command, action = 'tap', opts = {}) {
      const live = opts && opts.live ? { live: true } : {};
      if (client.isWsConnected()) {
        try {
          await client.sendWsCommand('send_command', {
            deviceId: String(deviceId),
            command: String(command),
            cmdAction: String(action),
            ...live
          });
          return { ok: true, ws: true };
        } catch (err) {
          if (err.hubChanged) throw err; // not again over HTTP: that is the new Hub
          // Fall back to HTTP
        }
      }
      return client.postJson('/api/ir-send', {
        deviceId: String(deviceId),
        command: String(command),
        action: String(action),
        ...live
      });
    },

    async sendDeviceCommand(deviceId, command) {
      return this.sendCommand(deviceId, command);
    },

    async captureIr() {
      /* the Hub waits up to 10 s for a button press (plus up to 5 s for an IR send to finish) */
      return client.request('/api/capture', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ timeout: 10 }),
        timeout: 20000
      });
    },

    async testLearnedIr(data) {
      return client.postJson('/api/ir-test-learned', data);
    },

    async saveLearnedCommand(data) {
      return client.postForm('/ir/command', data);
    },

    // config goes as one JSON field: copied flat on top, a config key named like a device field
    // (name, deviceId) replaced it
    async saveNewDevice(data) {
      const payload = { ...data };
      if (data.config && typeof data.config === 'object') {
        payload.config = JSON.stringify(data.config);
      }
      if (Array.isArray(data.commands)) {
        payload.commands = JSON.stringify(data.commands);
      }
      return client.postForm('/ir/new-device', payload);
    },

    async saveDeviceDetails(data) {
      const payload = { ...data };
      if (data.config && typeof data.config === 'object') {
        payload.config = JSON.stringify(data.config);
      }
      if (Array.isArray(data.commands)) {
        payload.commands = JSON.stringify(data.commands);
      }
      return client.postForm('/ir/device', payload);
    },

    async deleteDevice(deviceId) {
      return client.postForm(`/ir/delete-device?id=${encodeURIComponent(deviceId)}`, { deviceId, id: deviceId });
    },

    async saveDevicePower(data) {
      return client.postForm('/ir/device-power', data);
    },

    async saveDeviceMqtt(data) {
      return client.postForm('/ir/device-mqtt', data);
    },

    async testDeviceMqtt(params = {}) {
      const data = typeof params === 'object' ? params : { deviceId: String(params) };
      return client.postJson('/api/device-mqtt-test', data);
    },

    async deleteCommand(deviceId, command) {
      return client.postForm('/ir/delete-command', { deviceId, command });
    },

    async saveBatchCommands(deviceId, commands) {
      return postBatchPieces(commands || [], cmds => client.postJson('/api/commands-batch', { deviceId: String(deviceId), commands: cmds }));
    },

    /* The Hub sends the code as one press, as a tap of a saved command: repeats is that press's
       N (a device's pressMinRepeats, 0 included); left out, 3 as for a device without one */
    async sendDirectPronto(prontoHex, port = 7, repeats) {
      const n = Number(repeats);
      return client.postJson('/api/ir-send', {
        pronto: String(prontoHex),
        port: Number(port) || 7,
        ...(repeats != null && repeats !== '' && Number.isInteger(n) && n >= 0 ? { repeats: n } : {})
      });
    },

    // Alias for backwards compatibility
    async blastPronto(prontoHex, port = 7, repeats) {
      return this.sendDirectPronto(prontoHex, port, repeats);
    }
  };
}
