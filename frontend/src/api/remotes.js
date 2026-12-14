import { openMap, saveMap, copyMap, rfSlot } from '../../../web-shared/map_guard.mjs';
// Physical Remotes (RF & BT) API methods for Harmony Hub

export function createRemotesApi(client) {
  return {
    async getRemoteMappings(readOnly = false) {
      return readOnly ? client.request('/api/remote-mapping') : openMap(client, 0);
    },

    async saveRemoteMappings(data) {
      return saveMap(client, 0, data);
    },

    async getUiRemoteLayout() {
      return client.request('/api/ui-remote-layout');
    },

    async saveUiRemoteLayout(layouts) {
      return client.postJson('/api/ui-remote-layout', layouts);
    },

    async getRFMapping(slot = 1) {
      return openMap(client, rfSlot(slot));
    },

    async saveRFMapping(data, slot = 1) {
      return saveMap(client, rfSlot(slot), data);
    },

    async copyRFMapping(fromSlot, toSlot) {
      return copyMap(client, fromSlot, toSlot);
    },

    async getRfStatus() {
      return client.request('/api/rf/status');
    },

    async pushRfConfig() {
      return client.request('/api/rf/push-config', { method: 'POST' });
    },

    async pullRfConfig(slot = 1) {
      return client.request(`/api/rf/pull-config?slot=${slot}`, { method: 'POST' });
    },

    async getRfOtaStatus() {
      return client.request('/api/rf/ota-status');
    },

    async startRfOta(slot = 1) {
      return client.request(`/api/rf/ota-start?slot=${slot}`, { method: 'POST' });
    },

    async pairRfRemote(slot = 0) {
      const url = slot > 0 ? `/api/rf/pair?slot=${slot}` : '/api/rf/pair';
      return client.request(url, { method: 'POST' });
    },

    async stopPairRfRemote() {
      return client.request('/api/rf/stop-pair', { method: 'POST' });
    },

    async unpairRfRemote(slot = 0) {
      const url = slot > 0 ? `/api/rf/unpair?slot=${slot}` : '/api/rf/unpair';
      return client.request(url, { method: 'POST' });
    },

    async scanBtRemote() {
      return client.request('/api/remote-scan', { method: 'POST' });
    },

    async pairBtRemote(bdaddr, transport = 32) {
      return client.postForm('/api/remote-pair', { bdaddr: bdaddr || '', transport: String(transport) });
    },

    async getBtRemotePairStatus() {
      return client.request('/api/remote-pair-status');
    },

    /* Forget the pinned BLE remote: hub_btstack drops its address, bond and target */
    async unpairBtRemote() {
      return client.request('/api/remote-unpair', { method: 'POST' });
    }
  };
}
