// HID pages a keyboard-profile Bluetooth host gets (hub_btstack bt_pages.h): chosen when pairing
// and when connecting a host. The checkboxes carry data-bt-page="keyboard|media|mouse".
import { t } from '../i18n.js';
import { escapeHtml } from './app_icons_ui.js';

export const BT_PAGES = ['keyboard', 'media', 'mouse'];

export function btPagesHtml(pages = BT_PAGES) {
  return BT_PAGES.map(p => `
    <label class="mini" style="display:inline-flex; align-items:center; gap:3px; white-space:nowrap;">
      <input type="checkbox" data-bt-page="${p}" ${pages.includes(p) ? 'checked' : ''}>${escapeHtml(t(`bt_page_${p}`))}
    </label>`).join('');
}

// The pages row of a host in the host list ('' for a PS3 host, which has no pages)
export function btHostPagesRowHtml(host) {
  if (host.profile === 'ps3') return '';
  const pages = Array.isArray(host.pages) ? host.pages : BT_PAGES;
  return `<div class="bt-host-pages" data-addr="${escapeHtml(host.addr)}" data-pages="${escapeHtml(pages.join(','))}" style="display:flex; gap:10px; flex-wrap:wrap; align-items:center; width:100%;" title="${escapeHtml(t('bt_pages_repair_hint'))}">
    <span class="mini muted">${escapeHtml(t('bt_pages_label'))}</span>${btPagesHtml(pages)}
  </div>`;
}

// The pages checked under root, in BT_PAGES order
export function readBtPages(root) {
  if (!root) return [...BT_PAGES];
  return BT_PAGES.filter(p => root.querySelector(`input[data-bt-page="${p}"]`)?.checked);
}

export function samePages(a, b) {
  return BT_PAGES.every(p => (a || []).includes(p) === (b || []).includes(p));
}

// The pages row only means something for the keyboard profile
export function bindBtPagesToProfile(selectEl, pagesEl) {
  if (!selectEl || !pagesEl) return;
  const sync = () => { pagesEl.style.display = selectEl.value === 'ps3' ? 'none' : 'flex'; };
  selectEl.addEventListener('change', sync);
  sync();
}
