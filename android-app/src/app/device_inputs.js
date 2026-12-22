// A device's inputs (docs/API.md 3.2): a name and the device's command that selects it. The
// device editor edits them as a small table; the Hub checks the list again on save and answers
// 400 naming the entry. A Home Assistant device's list comes from its input select (12.2): shown,
// not edited.
import { escapeHtml } from '../html_escape.js';
import { t, tf } from '../i18n.js';

export const INPUTS_MAX = 32;
export const INPUT_NAME_MAX_BYTES = 63;

const utf8Bytes = s => new TextEncoder().encode(String(s)).length;
// the Hub compares names without case for ASCII letters only (strcasecmp)
const fold = s => String(s).replace(/[A-Z]/g, c => c.toLowerCase());

// The device's list as the Hub sends it ([] when it has none)
export function deviceInputs(dev) {
  return (Array.isArray(dev?.inputs) ? dev.inputs : [])
    .filter(e => e && typeof e === 'object')
    .map(e => ({ name: String(e.name ?? ''), command: String(e.command ?? '') }));
}

// A Home Assistant device (12.3): its list is set by Home Assistant
export function inputsReadOnly(dev) {
  return dev?.homeAssistant === true || (String(dev?.type || '') === 'HomeAssistant' && Boolean(dev?.ha?.key));
}

// The names of the device's commands that are sequences ("transport": "macro", docs/API.md 3.2):
// an input reached by several commands (InputTuner, then InputFM) names one
export function macroCommandNames(dev) {
  return (dev?.commands || []).filter(c => c && c.transport === 'macro' && c.name).map(c => String(c.name));
}

// The rows of the editor table: name field, command select (the device's commands, a sequence
// marked as one), remove button. A command the device does not have is not offered: its row asks
// for a command again, so the check before the save names the row (the Hub would refuse the save).
// A read-only list (a Home Assistant device's) shows its commands as they are.
export function renderInputRows(rows, commandNames, readOnly = false, macroNames = []) {
  if (!rows.length) return `<div class="mini muted dev-input-none">${escapeHtml(t('dev_inputs_none'))}</div>`;
  const names = [...new Set((commandNames || []).filter(Boolean).map(String))];
  const macros = new Set((macroNames || []).map(String));
  const label = n => (macros.has(n) ? tf('dev_inputs_cmd_macro', { name: n }) : n);
  return rows.map((r, i) => {
    const opts = [`<option value="">${escapeHtml(t('dev_inputs_cmd_choose'))}</option>`]
      .concat((names.includes(r.command) || !r.command || !readOnly ? names : [r.command, ...names])
        .map(n => `<option value="${escapeHtml(n)}"${n === r.command ? ' selected' : ''}>${escapeHtml(label(n))}</option>`));
    const dis = readOnly ? ' disabled' : '';
    return `<div class="dev-input-row" data-idx="${i}" style="display: grid; grid-template-columns: 1fr 1fr auto; gap: 4px; margin-top: 4px;">` +
      `<input type="text" class="form-control form-control-sm dev-input-name" maxlength="63" value="${escapeHtml(r.name)}"` +
      ` placeholder="${escapeHtml(t('dev_inputs_name_ph'))}" aria-label="${escapeHtml(t('dev_inputs_name_ph'))}"${dis}>` +
      `<select class="form-control form-control-sm dev-input-cmd" aria-label="${escapeHtml(t('dev_inputs_cmd_choose'))}"${dis}>${opts.join('')}</select>` +
      (readOnly ? '<span></span>' : `<button type="button" class="btn btn-xs btn-outline dev-input-remove" data-idx="${i}"` +
        ` title="${escapeHtml(t('dev_inputs_remove'))}" aria-label="${escapeHtml(t('dev_inputs_remove'))}">✕</button>`) +
      '</div>';
  }).join('');
}

// Rows being edited when the device's commands changed under them (a command renamed in the
// command dialog before the inputs were saved): each row follows its command by the command's id,
// as the Hub follows the stored list (before/after: the device's commands, {id, name}). A command
// with no id the Hub gave (a string), or one that is gone, leaves the row without a command.
export function followCommandRenames(rows, before, after) {
  const idOf = name => {
    const c = (before || []).find(b => b && b.name === name);
    return c && typeof c.id === 'string' && c.id ? c.id : null;
  };
  const afterNames = new Set((after || []).map(c => c && c.name).filter(Boolean));
  return rows.map(r => {
    if (!r.command) return r;
    const id = idOf(r.command);
    const now = id ? (after || []).find(c => c && c.id === id) : null;
    if (now && now.name) return { ...r, command: now.name };
    return afterNames.has(r.command) && !id ? r : { ...r, command: '' };
  });
}

// The rows as the table holds them now, as typed: a redraw while the user types (a row added, a
// live refresh) keeps a space at the end of a name. Trimmed only by checkInputRows/inputsPayload.
export function readInputRows(container) {
  if (!container) return [];
  return [...container.querySelectorAll('.dev-input-row')].map(row => ({
    name: row.querySelector('.dev-input-name')?.value ?? '',
    command: row.querySelector('.dev-input-cmd')?.value ?? ''
  }));
}

// The rows a save sends: names trimmed, then the empty rows (neither a name nor a command) left out
function filledRows(rows) {
  return rows.map(r => ({ name: String(r.name ?? '').trim(), command: r.command }))
    .filter(r => r.name || r.command);
}

// The checks the Hub makes, before the save: an error text, or null. A row with neither a name
// nor a command is an empty row the user added and did not fill: it is left out.
export function checkInputRows(rows) {
  const used = filledRows(rows);
  if (used.length > INPUTS_MAX) return tf('dev_inputs_err_max', { max: INPUTS_MAX });
  const seen = new Set();
  for (let i = 0; i < used.length; i++) {
    const r = used[i];
    const n = utf8Bytes(r.name);
    // eslint-disable-next-line no-control-regex
    if (n === 0 || n > INPUT_NAME_MAX_BYTES || /[\u0000-\u001f\u007f-\u009f]/.test(r.name))
      return tf('dev_inputs_err_name', { n: i + 1 });
    if (seen.has(fold(r.name))) return tf('dev_inputs_err_dup', { name: r.name });
    seen.add(fold(r.name));
    if (!r.command) return tf('dev_inputs_err_cmd', { name: r.name });
  }
  return null;
}

// Whether a device-details save sends the inputs table: only when the user changed it, and only
// for the device the table was drawn for. Left out, the Hub keeps its list (which follows command
// renames), so a save of another detail never overwrites a list changed meanwhile elsewhere.
export function inputsTableToSend({ readOnly, dirty, tableDeviceId, savedDeviceId }) {
  return !readOnly && !!dirty && tableDeviceId != null && String(tableDeviceId) === String(savedDeviceId);
}

// What the save sends: the filled rows ([] removes the list)
export function inputsPayload(rows) {
  return filledRows(rows);
}
