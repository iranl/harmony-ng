// HID pages a keyboard-profile Bluetooth host gets (hub_btstack bt_pages.h): chosen when pairing
// and when connecting a host. The checkboxes carry data-bt-page="keyboard|media|mouse".
export const BT_PAGES = ['keyboard', 'media', 'mouse'];

export function btPagesHtml(t, escapeHtml, pages = BT_PAGES) {
  return BT_PAGES.map(p => `
    <label class="mini" style="display:inline-flex; align-items:center; gap:3px; white-space:nowrap;">
      <input type="checkbox" data-bt-page="${p}" ${pages.includes(p) ? 'checked' : ''}>${escapeHtml(t(`bt_page_${p}`))}
    </label>`).join('');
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
