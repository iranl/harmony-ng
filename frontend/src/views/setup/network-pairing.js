// Add network device: the Hub's pairing session (/api/pair-session, pair_session.c).
// The Hub searches the network for devices its plugins know (an Apple TV, a Roku...), pairs the
// one picked (a code shown on the TV, or a prompt to accept), adds it as a device and, for the
// activities chosen, puts it in place of the device it replaces (the IR Apple TV) with its keys
// on every remote. The state comes over the WebSocket ("pair_session") and is polled as well, so
// a session started on a remote, or in another app, shows here too.
// A Hub without the session (404) is sent to the device's own Pair button instead.
import { h } from '../../utils/dom.js';
import { store } from '../../store.js';
import { api } from '../../api/index.js';
import { t } from '../../i18n/index.js';
import { createModal } from '../../components/modal.js';
import { toast } from '../../components/toast.js';

const POLL_MS = 1500;
const BUSY = new Set(['discovering', 'pairing', 'applying']);

async function call(action, body = {}) {
  try {
    return await api.pairSession(action, body);
  } catch (e) {
    return { ok: false, error: e.message, status: e.status, data: e.data };
  }
}

export async function openNetworkPairing() {
  let state = null;
  try {
    state = await api.getPairSession();
  } catch (e) {
    if (e.status === 404) {
      toast.error(t('np_old_hub', 'This Hub cannot search the network yet: add the device and use its Pair button.'));
      return;
    }
    toast.error(e.message);
    return;
  }

  const body = h('div', { className: 'np-body', style: { display: 'flex', flexDirection: 'column', gap: '10px', minWidth: '280px' } });
  let closed = false;
  let pinInput = null;
  let nameInput = null;
  let shown = '';      // the stage drawn
  let seen = 0;        // states taken in: a step's reply older than one of them is dropped
  const choices = {};  // activity id -> 'replace' | 'add' | 'skip'

  const modal = createModal({
    title: t('np_title', 'Add network device'),
    content: body,
    actions: [{
      label: t('close', 'Close'),
      onClick: () => true,
    }],
  });
  // the modal takes its backdrop off the page when closed: the poll then stops, and cancels a
  // session this dialog started and left half way
  const leftOpen = () => {
    if (closed) return false;
    if (modal.backdrop.parentNode) return true;
    closed = true;
    clearInterval(timer);
    off();
    const st = state?.stage;
    if (st && st !== 'idle' && st !== 'done' && st !== 'error' && state?.started_by === 'web') call('cancel', { client: 'web' });
    return false;
  };

  const line = (text, cls = 'text-dim') => h('div', { className: cls, text });
  const colored = (text, color) => h('div', { style: { color: `var(--${color})`, fontWeight: 'bold' }, text });
  // every command left on the old device, from each activity and remote of the result
  const keptOf = (r) => {
    const out = new Set();
    const walk = (o) => {
      if (!o || typeof o !== 'object') return;
      if (Array.isArray(o.kept)) o.kept.forEach(k => out.add(String(k)));
      Object.values(o).forEach(v => { if (v && typeof v === 'object') walk(v); });
    };
    walk(r);
    return [...out];
  };
  const btn = (text, onclick, variant = 'secondary') => h('button', { className: `btn btn-${variant} btn-sm`, text, onclick });

  async function step(action, extra = {}) {
    const mark = seen;
    const r = await call(action, { client: 'web', ...extra });
    if (r.ok === false) {
      toast.error(r.error || t('np_failed', 'Pairing failed'));
      if (r.status === 409 && r.data?.stage && seen === mark) render(r.data);
      return;
    }
    // the WebSocket or the poll may have brought a newer state while the step was out
    if (r.stage && seen === mark) render(r);
  }

  function render(s) {
    if (closed || !s) return;
    seen++;
    const sameStage = s.stage === shown;
    state = s;
    // keep what is being typed when the same stage arrives again
    if (sameStage && (s.stage === 'pin_required' || s.stage === 'paired')) return;
    shown = s.stage;
    const kids = [];
    const who = s.started_by && s.started_by !== 'web'
      ? line(t('np_started_by', 'Started from {who}', { who: s.started_by }))
      : null;
    if (s.device_name || s.plugin_name) kids.push(h('div', { style: { fontWeight: 'bold' }, text: s.device_name || s.plugin_name }));
    switch (s.stage) {
      case 'idle':
        kids.push(line(t('np_intro', 'The Hub looks for devices on your network that an installed plugin can control, such as an Apple TV or a Roku.')));
        kids.push(btn(t('np_search', 'Search the network'), () => step('discover'), 'primary'));
        break;
      case 'discovering':
        kids.push(line(t('np_searching', 'Searching the network...')));
        break;
      case 'choose': {
        const cands = s.candidates || [];
        if (!cands.length) {
          kids.push(line(t('np_none', 'No devices found. Is the plugin installed and the device on?')));
          kids.push(btn(t('np_search_again', 'Search again'), () => step('discover', { force: true }), 'primary'));
          break;
        }
        kids.push(line(t('np_pick', 'Pick the device to pair:')));
        cands.forEach((c, i) => {
          const sub = [c.plugin_name, c.model, c.host].filter(Boolean).join(' · ');
          kids.push(h('div', {
            className: 'card', style: { padding: '10px', margin: 0, cursor: 'pointer' },
            onclick: () => step('start', { candidate: i }),
          }, [
            h('div', { style: { fontWeight: 'bold' }, text: c.name }),
            h('div', { className: 'text-dim', style: { fontSize: '12px' }, text: c.device_id
              ? `${sub} · ${t('np_already', 'already added as {name}', { name: c.device_name || c.device_id })}` : sub }),
          ]));
        });
        kids.push(btn(t('np_search_again', 'Search again'), () => step('discover', { force: true })));
        break;
      }
      case 'pairing':
        kids.push(line(t('np_connecting', 'Connecting...')));
        break;
      case 'pin_required': {
        kids.push(line(s.message || t('np_enter_code', 'Enter the code shown on the TV:'), ''));
        pinInput = h('input', {
          type: 'text', className: 'form-input', inputMode: 'numeric', autocomplete: 'one-time-code',
          maxLength: s.pin_length || 8, style: { fontSize: '22px', letterSpacing: '6px', textAlign: 'center' },
          onkeydown: (e) => { if (e.key === 'Enter') sendPin(); },
        });
        kids.push(pinInput);
        kids.push(line(t('np_code_remote', 'You can also type it on any remote\'s number keys.')));
        kids.push(btn(t('np_send_code', 'Send code'), () => sendPin(), 'primary'));
        setTimeout(() => pinInput?.focus(), 50);
        break;
      }
      case 'confirm_on_device':
      case 'listening':
        kids.push(line(s.message || t('np_confirm', 'Accept the request on the device.'), ''));
        break;
      case 'paired': {
        nameInput = h('input', { type: 'text', className: 'form-input', value: s.device_name || '' });
        kids.push(h('label', { className: 'form-label', text: t('np_name', 'Device name') }), nameInput);
        const acts = (s.activities || []).filter(a => a.suggest !== 'keep');
        if (acts.length) {
          kids.push(h('label', { className: 'form-label', text: t('np_activities', 'Use it in these activities') }));
          acts.forEach(a => {
            choices[a.id] = a.suggest === 'replace' ? 'replace' : 'skip';
            const sel = h('select', { className: 'form-input', onchange: (e) => { choices[a.id] = e.target.value; } }, [
              a.replaces ? h('option', { value: 'replace', text: t('np_replace', 'Replace the old device') }) : null,
              h('option', { value: 'add', text: t('np_add', 'Add it') }),
              h('option', { value: 'skip', text: t('np_skip', 'Leave as is') }),
            ].filter(Boolean));
            sel.value = choices[a.id];
            kids.push(h('div', { style: { display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: '8px' } }, [
              h('span', { text: a.name }), sel,
            ]));
          });
        }
        kids.push(btn(t('np_save', 'Save'), () => finish(), 'primary'));
        break;
      }
      case 'applying':
        kids.push(line(t('np_saving', 'Saving the device, activities and remote keys...')));
        break;
      case 'done': {
        const kept = keptOf(s.result);
        kids.push(colored(t('np_done', 'Device added.'), 'success'));
        if (kept.length) {
          kids.push(line(t('np_kept', 'Left on the old device (no matching command): {list}', { list: kept.join(', ') })));
        }
        kids.push(btn(t('np_another', 'Add another'), () => step('discover', { force: true })));
        break;
      }
      case 'error':
      default:
        kids.push(colored(s.error || s.message || t('np_failed', 'Pairing failed'), 'danger'));
        kids.push(btn(t('np_try_again', 'Try again'), () => step('discover', { force: true }), 'primary'));
        break;
    }
    if (BUSY.has(s.stage)) kids.push(line('…'));
    if (who) kids.push(who);
    if (s.stage !== 'idle' && s.stage !== 'done' && s.stage !== 'error') {
      kids.push(btn(t('cancel_btn', 'Cancel'), () => step('cancel')));
    }
    body.replaceChildren(...kids);
  }

  function sendPin() {
    const pin = (pinInput?.value || '').trim();
    if (!pin) return undefined;
    return step('pin', { pin });
  }

  function finish() {
    const activities = Object.entries(choices)
      .filter(([, mode]) => mode !== 'skip')
      .map(([id, mode]) => {
        const a = (state.activities || []).find(x => String(x.id) === String(id));
        return mode === 'replace' ? { id, mode, replaces: a?.replaces } : { id, mode };
      });
    step('finish', { name: nameInput?.value.trim() || state.device_name, activities });
  }

  const off = store.on('pairSession', (s) => render(s));
  const timer = setInterval(async () => {
    if (!leftOpen()) return;
    try {
      render(await api.getPairSession());
    } catch { /* the WebSocket still brings it */ }
  }, POLL_MS);
  render(state);
  // A session nobody runs yet: start the search at once
  if (state.stage === 'idle' || state.stage === 'done' || state.stage === 'error') step('discover', { force: true });
}
