// Connection monitor and health checker for Harmony Hub
import { store } from '../store.js';
import { api } from '../api/index.js';

class ConnectionMonitor {
  constructor() {
    this.timer = null;
    this.intervalMs = 5000;
    this.isPolling = false;
  }

  start() {
    this.stop();
    this.checkHealth();
    this.timer = setInterval(() => this.checkHealth(), this.intervalMs);

    // Setup WS status listener
    api.onWsStatus = (connected) => {
      const wasConnected = store.get('connection.wsConnected');
      store.update({
        'connection.wsConnected': connected,
        'connection.online': connected || store.get('connection.online'),
      });
      // Events sent while the socket was down are lost: read the state again after a drop
      if (!connected && wasConnected) this.wsDropped = true;
      if (connected && this.wsDropped) {
        this.wsDropped = false;
        this.refreshData();
      }
    };

    // Setup WS message listener
    api.onWsMessage = (msg) => {
      this.handleWsMessage(msg);
    };
  }

  stop() {
    if (this.timer) {
      clearInterval(this.timer);
      this.timer = null;
    }
  }

  async checkHealth() {
    if (this.isPolling) return;
    this.isPolling = true;

    try {
      const res = await api.testConnection();
      if (res.ok) {
        const wasOffline = !store.get('connection.online');
        store.update({
          'connection.online': true,
          'connection.failures': 0,
          'connection.reconnecting': false,
        });

        if (wasOffline) {
          // Trigger refresh of inventory and activities
          this.refreshData();
        }
      } else {
        const failures = (store.get('connection.failures') || 0) + 1;
        store.update({
          'connection.failures': failures,
          'connection.online': failures < 3,
        });
      }
    } catch {
      const failures = (store.get('connection.failures') || 0) + 1;
      store.update({
        'connection.failures': failures,
        'connection.online': failures < 3,
      });
    } finally {
      this.isPolling = false;
    }
  }

  async refreshData() {
    try {
      const [inv, acts] = await Promise.all([
        api.getInventory().catch(() => ({ devices: [] })),
        api.getActivities().catch(() => ({ activities: [], currentId: '-1' })),
      ]);

      store.update({
        devices: inv.devices || [],
        'activities.list': acts.activities || [],
        'activities.currentId': acts.currentId || '-1',
        'activities.currentName': acts.currentName || 'PowerOff',
      });
    } catch (e) {
      console.warn('Failed to refresh data on reconnect:', e);
    }
  }

  // activity_state (also inside the snapshot): 0 idle, 1 starting, 2 running, 3 stopping
  applyActivityState(st) {
    if (!st || typeof st !== 'object') return;
    const code = typeof st.state === 'number' ? st.state
      : ({ idle: 0, starting: 1, running: 2, stopping: 3 })[st.stateName ?? st.state];
    if (code === 1 || code === 3) {
      store.set('activities.transitioning', true);
      return;
    }
    if (code !== 0 && code !== 2) return;
    const curId = code === 0 ? '-1' : String(st.activity ?? '-1');
    this.setCurrentActivity(curId);
  }

  setCurrentActivity(curId) {
    const acts = store.get('activities.list') || [];
    const act = acts.find(a => String(a.id) === curId);
    store.update({
      'activities.currentId': curId,
      'activities.currentName': act ? act.name : (curId === '-1' ? 'PowerOff' : curId),
      'activities.transitioning': false,
      'activities.progress': null,
    });
  }

  handleWsMessage(data) {
    if (!data) return;

    // Every Hub message carries "type" (hub_events.c); the first frame after a connect is a
    // snapshot of the current state
    if (data.type === 'snapshot') {
      this.applyActivityState(data.activity_state);
      if (data.rf_status) store.set('rfStatus', data.rf_status);
      if (data.bt_status) store.set('btStatus', data.bt_status);
      if (data.mqtt_status) store.set('mqttStatus', data.mqtt_status);
    } else if (data.type === 'activity_state') {
      this.applyActivityState(data);
    } else if (data.type === 'activity_progress') {
      // state "running"/2 or "idle"/0 means the switch finished
      const actId = String(data.activityId || data.activity || '-1');
      const finished = data.state === 'running' || data.state === 'idle' || data.stateCode === 2 || data.stateCode === 0;
      if (finished) {
        this.setCurrentActivity((data.state === 'idle' || data.stateCode === 0) ? '-1' : actId);
      } else {
        store.update({
          'activities.transitioning': true,
          'activities.progress': data,
        });
      }
    } else if (data.type === 'config_changed') {
      // devices, activities, settings or remote maps changed on the Hub
      clearTimeout(this.configRefreshTimer);
      this.configRefreshTimer = setTimeout(() => this.refreshData(), 800);
    } else if (data.type === 'rf_status') {
      store.set('rfStatus', data);
    } else if (data.type === 'bt_status') {
      store.set('btStatus', data);
    } else if (data.type === 'mqtt_status') {
      store.set('mqttStatus', data);
    } else if (data.type === 'pair_session') {
      store.set('pairSession', data);  // views/setup/network-pairing.js
    }
  }
}

export const connection = new ConnectionMonitor();
export default connection;
