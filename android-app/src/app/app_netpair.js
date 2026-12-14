// Add network device: the Hub's pairing session (/api/pair-session, pair_session.c), as in the
// new web UI (frontend/src/views/setup/network-pairing.js). The Hub searches the network for
// devices its plugins know (an Apple TV, a Roku...), pairs the one picked (a code shown on the
// TV, or a prompt to accept), adds it as a device and, for the activities chosen, puts it in
// place of the device it replaces with its keys on every remote. The state comes over the
// WebSocket ("pair_session", onPairSession) and is polled as well, so a session started on a
// remote shows here too. A Hub without the session (404) is sent to the plugin's Pair button.
import { HarmonyAppPlugins } from './app_plugins.js';
import { showToast } from './app_icons_ui.js';
import { t, tf } from '../i18n.js';

const POLL_MS = 1500;
const BUSY = new Set(['discovering', 'pairing', 'applying']);
const ENDED = new Set(['idle', 'done', 'error']);

function el(tag, props = {}, kids = []) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (v === undefined || v === null) continue;
    if (k === 'text') e.textContent = v;
    else if (k === 'style') e.style.cssText = v;
    else if (k.startsWith('on') && typeof v === 'function') e.addEventListener(k.slice(2), v);
    else if (k === 'className' || k === 'value' || k === 'maxLength' || k === 'type') e[k] = v;
    else e.setAttribute(k, String(v));
  }
  kids.filter(Boolean).forEach(k => e.appendChild(typeof k === 'string' ? document.createTextNode(k) : k));
  return e;
}

// every command left on the old device, from each activity and remote of the result
function keptOf(r) {
  const out = new Set();
  const walk = (o) => {
    if (!o || typeof o !== 'object') return;
    if (Array.isArray(o.kept)) o.kept.forEach(k => out.add(String(k)));
    Object.values(o).forEach(v => { if (v && typeof v === 'object') walk(v); });
  };
  walk(r);
  return [...out];
}

export class HarmonyAppNetPair extends HarmonyAppPlugins {
  async netPairCall(action, body = {}) {
    try {
      return await this.client.pairSession(action, { client: 'app', ...body });
    } catch (e) {
      return { ok: false, error: e.message, status: e.status, data: e.data };
    }
  }

  // The WebSocket's pair_session event (app_core.js)
  onPairSession(data) {
    if (this._np && !this._np.closed) this.renderNetPair(data);
  }

  async openNetworkPairing() {
    if (this._np && !this._np.closed) return;
    let state;
    try {
      state = await this.client.getPairSession();
    } catch (e) {
      showToast(e.status === 404
        ? t('np_old_hub', 'This Hub cannot search the network yet: add the device and use its Pair button.')
        : e.message, 'error');
      return;
    }
    const body = el('div', { style: 'display:flex;flex-direction:column;gap:10px;' });
    const closeBtn = el('button', { type: 'button', className: 'btn btn-xs btn-ghost', text: '✕', style: 'font-size:16px;' });
    const overlay = el('div', {
      id: 'netPairModal', className: 'modal-overlay',
      style: 'display:flex;position:fixed;inset:0;background:rgba(0,0,0,0.65);z-index:9999;align-items:center;justify-content:center;',
    }, [el('div', { className: 'card', style: 'width:90%;max-width:440px;max-height:85vh;overflow:auto;padding:20px;background:var(--bg-card);border:1px solid var(--border);border-radius:12px;' }, [
      el('div', { style: 'display:flex;justify-content:space-between;align-items:center;margin-bottom:14px;' }, [
        el('h3', { style: 'margin:0;font-size:16px;font-weight:600;', text: t('np_title', 'Add network device') }), closeBtn,
      ]),
      body,
    ])]);
    document.body.appendChild(overlay);
    const np = this._np = { closed: false, body, overlay, state: null, shown: '', seen: 0, choices: {}, pin: null, name: null };
    const close = () => {
      if (np.closed) return;
      np.closed = true;
      clearInterval(np.timer);
      overlay.remove();
      const st = np.state;
      if (st && !ENDED.has(st.stage) && st.started_by === 'app') this.netPairCall('cancel');
    };
    np.close = close;
    closeBtn.addEventListener('click', close);
    np.timer = setInterval(async () => {
      if (np.closed) return;
      try {
        this.renderNetPair(await this.client.getPairSession());
      } catch { /* the WebSocket still brings it */ }
    }, POLL_MS);
    this.renderNetPair(state);
    if (ENDED.has(state.stage)) this.netPairStep('discover', { force: true });
  }

  async netPairStep(action, extra = {}) {
    const np = this._np;
    if (!np || np.closed) return;
    const mark = np.seen;
    const r = await this.netPairCall(action, extra);
    if (r.ok === false) {
      showToast(r.error || t('np_failed', 'Pairing failed'), 'error');
      if (r.status === 409 && r.data?.stage && np.seen === mark) this.renderNetPair(r.data);
      return;
    }
    // the WebSocket or the poll may have brought a newer state while the step was out
    if (r.stage && np.seen === mark) this.renderNetPair(r);
  }

  renderNetPair(s) {
    const np = this._np;
    if (!np || np.closed || !s) return;
    np.seen++;
    const same = s.stage === np.shown;
    np.state = s;
    // keep what is being typed when the same stage arrives again
    if (same && (s.stage === 'pin_required' || s.stage === 'paired')) return;
    np.shown = s.stage;
    const line = (text, style = '') => el('div', { className: 'muted mini', style, text });
    const strong = (text, color) => el('div', { style: `font-weight:600;${color ? `color:var(--${color});` : ''}`, text });
    const btn = (text, fn, primary) => el('button', { type: 'button', className: `btn btn-sm ${primary ? 'btn-primary' : 'btn-outline'}`, text, onclick: fn });
    const step = (a, x) => this.netPairStep(a, x);
    const kids = [];
    if (s.device_name || s.plugin_name) kids.push(strong(s.device_name || s.plugin_name));
    switch (s.stage) {
      case 'idle':
        kids.push(line(t('np_intro', 'The Hub looks for devices on your network that an installed plugin can control, such as an Apple TV or a Roku.')));
        kids.push(btn(t('np_search', 'Search the network'), () => step('discover'), true));
        break;
      case 'discovering':
        kids.push(line(t('np_searching', 'Searching the network...')));
        break;
      case 'choose': {
        const cands = s.candidates || [];
        if (!cands.length) {
          kids.push(line(t('np_none', 'No devices found. Is the plugin installed and the device on?')));
          kids.push(btn(t('np_search_again', 'Search again'), () => step('discover', { force: true }), true));
          break;
        }
        kids.push(line(t('np_pick', 'Pick the device to pair:')));
        cands.forEach((c, i) => {
          const sub = [c.plugin_name, c.model, c.host].filter(Boolean).join(' · ');
          kids.push(el('div', {
            className: 'card np-cand', style: 'padding:10px;margin:0;cursor:pointer;',
            onclick: () => step('start', { candidate: i }),
          }, [
            strong(c.name),
            line(c.device_id ? `${sub} · ${tf('np_already', { name: c.device_name || c.device_id }, 'already added as {name}')}` : sub),
          ]));
        });
        kids.push(btn(t('np_search_again', 'Search again'), () => step('discover', { force: true })));
        break;
      }
      case 'pairing':
        kids.push(line(t('np_connecting', 'Connecting...')));
        break;
      case 'pin_required': {
        kids.push(el('div', { text: s.message || t('np_enter_code', 'Enter the code shown on the TV:') }));
        const send = () => {
          const pin = (np.pin?.value || '').trim();
          return pin ? step('pin', { pin }) : undefined;
        };
        np.pin = el('input', {
          type: 'text', className: 'form-control', inputmode: 'numeric', autocomplete: 'one-time-code',
          maxLength: s.pin_length || 8, style: 'text-align:center;font-size:24px;font-family:monospace;letter-spacing:6px;',
          onkeydown: (e) => (e.key === 'Enter' ? send() : undefined),
        });
        np.sendPin = send;
        kids.push(np.pin);
        kids.push(line(t('np_code_remote', 'You can also type it on any remote\'s number keys.')));
        kids.push(btn(t('np_send_code', 'Send code'), send, true));
        setTimeout(() => np.pin?.focus?.(), 50);
        break;
      }
      case 'confirm_on_device':
      case 'listening':
        kids.push(el('div', { text: s.message || t('np_confirm', 'Accept the request on the device.') }));
        break;
      case 'paired': {
        np.name = el('input', { type: 'text', className: 'form-control', value: s.device_name || '' });
        kids.push(el('label', { style: 'font-size:12px;font-weight:600;', text: t('np_name', 'Device name') }), np.name);
        np.choices = {};
        const acts = (s.activities || []).filter(a => a.suggest !== 'keep');
        if (acts.length) kids.push(el('label', { style: 'font-size:12px;font-weight:600;', text: t('np_activities', 'Use it in these activities') }));
        acts.forEach(a => {
          np.choices[a.id] = a.suggest === 'replace' ? 'replace' : 'skip';
          const sel = el('select', { className: 'form-control', style: 'max-width:200px;', onchange: (e) => { np.choices[a.id] = e.target.value; } }, [
            a.replaces ? el('option', { value: 'replace', text: t('np_replace', 'Replace the old device') }) : null,
            el('option', { value: 'add', text: t('np_add', 'Add it') }),
            el('option', { value: 'skip', text: t('np_skip', 'Leave as is') }),
          ]);
          sel.value = np.choices[a.id];
          kids.push(el('div', { style: 'display:flex;align-items:center;justify-content:space-between;gap:8px;' }, [el('span', { text: a.name }), sel]));
        });
        kids.push(btn(t('np_save', 'Save'), () => this.netPairFinish(), true));
        break;
      }
      case 'applying':
        kids.push(line(t('np_saving', 'Saving the device, activities and remote keys...')));
        break;
      case 'done': {
        const kept = keptOf(s.result);
        kids.push(strong(t('np_done', 'Device added.'), 'success'));
        if (kept.length) kids.push(line(tf('np_kept', { list: kept.join(', ') }, 'Left on the old device (no matching command): {list}')));
        kids.push(btn(t('np_another', 'Add another'), () => step('discover', { force: true })));
        break;
      }
      case 'error':
      default:
        kids.push(strong(s.error || s.message || t('np_failed', 'Pairing failed'), 'danger'));
        kids.push(btn(t('np_try_again', 'Try again'), () => step('discover', { force: true }), true));
        break;
    }
    if (BUSY.has(s.stage)) kids.push(line('…'));
    if (s.started_by && s.started_by !== 'app') kids.push(line(tf('np_started_by', { who: s.started_by }, 'Started from {who}')));
    if (!ENDED.has(s.stage)) kids.push(btn(t('cancel', 'Cancel'), () => step('cancel')));
    np.body.replaceChildren(...kids);
  }

  netPairFinish() {
    const np = this._np;
    if (!np) return undefined;
    const activities = Object.entries(np.choices)
      .filter(([, mode]) => mode !== 'skip')
      .map(([id, mode]) => {
        const a = (np.state.activities || []).find(x => String(x.id) === String(id));
        return mode === 'replace' ? { id, mode, replaces: a?.replaces } : { id, mode };
      });
    return this.netPairStep('finish', { name: np.name?.value.trim() || np.state.device_name, activities });
  }
}
