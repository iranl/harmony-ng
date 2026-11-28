import { t, tf } from '../i18n.js';

/* The device setup page's box for the code a legacy PIN host (a PS3) shows while it pairs.
 * Not window.prompt: a prompt blocks the page, so the pairing poll stopped while it was open
 * (and the Android webview froze). The box leaves the page running.
 * Send: spaces are dropped (a code typed in groups); anything else that is not 1 to 16 digits
 * keeps the box open with the invalid-entry text. Cancel, the close button or Escape cancel the
 * held request. close() only hides the box (the request ended, or another one replaced it). */
export function createBtPinDialog({ onSend, onCancel }) {
  let overlay = null;
  let msg = null;
  let input = null;
  let err = null;

  const el = (tag, props = {}, style = {}) => {
    const e = document.createElement(tag);
    Object.assign(e, props);
    Object.assign(e.style, style);
    return e;
  };

  const hide = () => {
    if (overlay) overlay.style.display = 'none';
  };

  const send = async () => {
    const code = String(input.value || '').replace(/\s+/g, '');
    if (!/^\d{1,16}$/.test(code)) {
      err.textContent = t('bt_pin_invalid');
      err.style.display = 'block';
      return;
    }
    hide();
    await onSend(code);
  };

  const cancel = async () => {
    hide();
    await onCancel();
  };

  const build = () => {
    overlay = el('div', { id: 'btPinDialog', className: 'modal-overlay' }, {
      display: 'none', position: 'fixed', inset: '0', background: 'rgba(0,0,0,0.65)', zIndex: '9999',
      alignItems: 'center', justifyContent: 'center',
    });
    const card = el('div', { className: 'card' }, {
      width: '90%', maxWidth: '420px', padding: '20px', background: 'var(--bg-card)',
      border: '1px solid var(--accent)', borderRadius: '12px',
    });
    msg = el('div', { id: 'btPinDialogMsg' }, { fontWeight: '700', marginBottom: '10px' });
    input = el('input', { id: 'btPinDialogInput', className: 'form-control', placeholder: t('bt_pin_placeholder'), autocomplete: 'off' },
      { width: '100%', letterSpacing: '2px', marginBottom: '8px' });
    input.setAttribute('type', 'text');
    input.setAttribute('inputmode', 'numeric');
    input.setAttribute('maxlength', '40');
    err = el('div', { id: 'btPinDialogError' }, { display: 'none', color: 'var(--danger)', fontSize: '12px', marginBottom: '8px' });
    const row = el('div', {}, { display: 'flex', justifyContent: 'flex-end', gap: '8px' });
    const cancelBtn = el('button', { id: 'btPinDialogCancel', className: 'btn btn-sm btn-secondary', textContent: t('cancel') });
    const sendBtn = el('button', { id: 'btPinDialogSend', className: 'btn btn-sm btn-primary', textContent: t('bt_pin_send') });
    cancelBtn.setAttribute('type', 'button');
    sendBtn.setAttribute('type', 'button');
    cancelBtn.addEventListener('click', cancel);
    sendBtn.addEventListener('click', send);
    input.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') { e.preventDefault(); return send(); }
      if (e.key === 'Escape') { e.preventDefault(); return cancel(); }
      return undefined;
    });
    row.append(cancelBtn, sendBtn);
    card.append(msg, input, err, row);
    overlay.appendChild(card);
    document.body.appendChild(overlay);
  };

  return {
    open(name) {
      if (!overlay) build();
      msg.textContent = tf('bt_pin_waiting', { name });
      input.value = '';
      err.textContent = '';
      err.style.display = 'none';
      overlay.style.display = 'flex';
      input.focus();
    },
    setName(name) {
      if (msg) msg.textContent = tf('bt_pin_waiting', { name });
    },
    isOpen() {
      return !!overlay && overlay.style.display !== 'none';
    },
    close: hide,
  };
}
