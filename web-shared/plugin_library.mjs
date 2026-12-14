// Shared presentation only. The Hub decides access, compatibility and lifecycle.
// Never make an image request to a catalog, even if it supplies artwork or an ID
// that looks like a path. These keys select fixed local CSS illustrations.
import { hubRam } from './hub_ram.mjs';

const artwork = new Map([
  ['apple-tv', 'streamer'], ['roku-ecp', 'stick'], ['ps3-bd-remote', 'remote'],
  ['lg-webos', 'television'], ['sony-bravia', 'television'], ['android-tv', 'television'],
  ['samsung-tv', 'television'], ['ps5-remote', 'gamepad'], ['ps5-wake', 'gamepad'],
  ['switch2-wake', 'gamepad'], ['wol', 'wake'],
]);

const clean = s => typeof s === 'string' ? s.trim() : '';
const counter = n => Number.isSafeInteger(n) && n >= 0;
const fold = text => text.normalize('NFKD').replace(/\p{M}/gu, '').toLowerCase().replace(/[-_]+/g, ' ');

const record = v => !!v && typeof v === 'object' && !Array.isArray(v);

export function pluginInfo(p = {}) {
  const manifest = p.manifest || {};
  const declared = p.kind ?? manifest.kind;
  const device = p.device_definition ?? manifest.device_definition;
  const input = p.remote_definition ?? manifest.remote_definition;
  const contradicts = (p.kind != null && manifest.kind != null && p.kind !== manifest.kind)
    || (declared != null && !['device', 'remote'].includes(declared))
    || [p.plugin_api, manifest.plugin_api].some(n => n !== undefined && n !== 1);
  // Older Hubs may give only the definition. Never guess a type from the ID.
  const isDevice = declared === 'device' || record(device);
  const isRemote = declared === 'remote' || record(input);
  const kind = contradicts || !!isDevice === !!isRemote ? '' : isRemote ? 'remote' : 'device';
  const title = clean(p.name) || clean(p.id);
  const search = fold([title, p.id, p.description, p.author, device?.display_name, p.version].map(clean).join(' '));
  return { title, kind, search, art: artwork.get(p.id) || 'package' };
}

export function matchesPlugin(info, kind, search) {
  return (!kind || info.kind === kind)
    && fold(search).trim().split(/\s+/).every(word => info.search.includes(word));
}

export function showBytes(n) {
  if (!counter(n)) return '';
  if (n >= 1048576) return Math.round(n / 1048576 * 100) / 100 + ' MiB';
  return n >= 1024 ? Math.round(n / 1024 * 10) / 10 + ' KiB' : n + ' B';
}

export function capacity(total, available) {
  if (!counter(total) || !total || !counter(available) || available > total) return null;
  return { total, available, used: total - available };
}

export function memoryOf(raw) {
  const total = raw?.mem_total_kb, left = raw?.mem_available_kb;
  if (!counter(total) || !counter(left) || raw?.ok === false) return null;
  return capacity(total * 1024, left * 1024);
}

// A shared process is not a per-plugin measurement. RSS is not additional
// memory on top of the Hub meter. Missing measurements stay unknown.
export function pluginFacts(p, installed) {
  const { kind } = pluginInfo(p);
  const device = p.device_definition ?? p.manifest?.device_definition;
  const remote = p.remote_definition ?? p.manifest?.remote_definition;
  const facts = [];
  if (kind === 'device' && Array.isArray(device?.default_commands)) {
    facts.push(['commands', device.default_commands.length]);
  }
  if (kind === 'remote' && record(remote?.buttons)) {
    facts.push(['buttons', Object.keys(remote.buttons).length]);
  }
  if (installed) {
    facts.push(['installed_size', showBytes(p.size_bytes)]);
    if (kind === 'device' && p.running === true && p.enabled !== false && p.compatible !== false) {
      const known = counter(p.pid) && p.pid > 0 && counter(p.rss_kb) && p.rss_kb > 0;
      facts.push(['rss', known ? showBytes(p.rss_kb * 1024) : '']);
    }
  }
  // The Hub can promote a different version and digest while leaving the old
  // package sizes in the catalog. Do not describe those as this download.
  return facts;
}

function el(tag, name, text) {
  const out = document.createElement(tag);
  if (name) out.className = name;
  if (text != null) out.textContent = text;
  return out;
}
function button(label, name) {
  const b = el('button', name, label);
  b.type = 'button';
  return b;
}

function meter(title, info, t, storage = false) {
  const box = el('div', 'pl-meter');
  const value = info ? t('plg_lib_free').replace('{size}', showBytes(info.available)) : t('unknown');
  box.append(el('strong', '', title), el('span', '', value));
  if (info) {
    const bar = el('progress');
    bar.max = info.total;
    bar.value = info.used;
    bar.setAttribute('aria-label', title);
    const pct = Math.round(100 * info.used / info.total);
    const used = t('plg_storage_used').replace('{pct}', String(pct));
    bar.title = used + ' · ' + value + ' / ' + showBytes(info.total);
    if (storage && info.used > info.total * .9) {
      box.classList.add('pl-low');
      box.querySelector('span').textContent = used + ' · ' + value;
    }
    bar.setAttribute('aria-valuetext', bar.title);
    box.appendChild(bar);
  }
  return box;
}

// Discard a late read even if a client instance was reused on another Hub.
export function sameConnection(client) {
  const { hub, baseUrl, sessionVersion } = client;
  return () => client.hub === hub && client.baseUrl === baseUrl && client.sessionVersion === sessionVersion;
}

// A user-initiated read for older Hubs. Never send a management request on
// discovery, on an anonymous session, after switching connections or on a timer.
export async function checkMemory(client, current) {
  if (!current()) return null;
  const status = await client.getStatus();
  if (!current() || status?.ok === false || status?.role !== 'admin' || status.auth_enabled !== true ||
      !clean(status.hub_id) || status.hub_id === 'unknown') return null;
  const raw = memoryOf(status) ? status : await client.getSystemInfo();
  if (!current() || !raw || raw.ok === false ||
      (raw.hub_id && raw.hub_id !== status.hub_id) ||
      (raw.hub_name && raw.hub_name !== status.hub_name) ||
      (status.mem_total_kb !== undefined && raw.mem_total_kb !== status.mem_total_kb)) return null;
  return { memory: memoryOf(raw), ram: hubRam(status, raw), name: clean(status.hub_name) };
}

export function summary(root, data, name, t, client, current) {
  if (!root) return;
  root.textContent = '';
  root.hidden = false;
  const store = capacity(data?.storage?.total_bytes, data?.storage?.free_bytes);
  const memory = memoryOf(data);
  const identity = el('div', 'pl-hub');
  const title = el('strong', '', clean(name) || 'Harmony Hub');
  const ramText = s => s === 'RAM unknown' ? 'RAM · ' + t('unknown') : s;
  const detail = el('span', '', ramText(hubRam(data)));
  const label = el('div');
  label.append(title, detail);
  identity.append(el('div', 'pl-puck'), label);
  const ram = el('div', 'pl-ram');
  ram.setAttribute('aria-live', 'polite');
  let shown;
  const render = value => {
    shown = value;
    ram.textContent = '';
    ram.appendChild(meter(t('plg_lib_memory'), value, t));
  };
  root.append(identity, meter(t('plg_lib_storage'), store, t, true), ram);
  const redraw = () => {
    root.replaceChildren(identity, meter(t('plg_lib_storage'), store, t, true), ram);
    if (ram.querySelector('.pl-meter')) render(shown);
  };
  if (memory || !client) {
    render(memory);
    return redraw;
  }
  const check = button(t('plg_lib_check'), 'pl-button');
  check.setAttribute('data-i18n', 'plg_lib_check');
  check.addEventListener('click', async () => {
    check.disabled = true;
    check.textContent = t('loading');
    const valid = () => check.isConnected && current();
    let result;
    try { result = await checkMemory(client, valid); } catch { /* leave unknown */ }
    if (!valid()) return;
    if (result) {
      detail.textContent = ramText(result.ram);
      if (result.name) title.textContent = result.name;
    }
    render(result?.memory);
  });
  ram.appendChild(check);
  return redraw;
}

// Keep controls in their original handlers. Filtering only changes visibility.
// The view receives no credentials, device configuration or executable markup.
export function libraryFilter(root, t) {
  let entries = [];
  let kind = '';
  const controls = el('div', 'pl-switches');
  const search = el('input', 'pl-search');
  search.type = 'search';
  search.placeholder = t('plg_lib_search');
  search.setAttribute('aria-label', search.placeholder);
  search.setAttribute('data-i18n-placeholder', 'plg_lib_search');
  search.setAttribute('data-i18n-aria-label', 'plg_lib_search');
  search.setAttribute('maxlength', '128');
  const reset = button(t('plg_lib_reset'), 'pl-button');
  const none = el('div', 'pl-none');
  none.setAttribute('role', 'status');
  const empty = el('span', '', t('plg_lib_none'));
  empty.setAttribute('data-i18n', 'plg_lib_none');
  reset.setAttribute('data-i18n', 'plg_lib_reset');
  none.append(empty, reset);
  const buttons = [];
  function apply() {
    let count = 0;
    for (const { card, info } of entries) {
      card.hidden = !matchesPlugin(info, kind, search.value);
      if (!card.hidden) count++;
    }
    none.hidden = !entries.length || count > 0;
    for (const [b, key] of buttons) b.setAttribute('aria-pressed', String(kind === key));
  }
  for (const [key, label] of [['', 'plg_lib_all'], ['device', 'plg_lib_devices'], ['remote', 'plg_lib_remotes']]) {
    const b = button(t(label), 'pl-filter');
    b.setAttribute('data-i18n', label);
    b.addEventListener('click', () => { kind = key; apply(); });
    buttons.push([b, key]);
    controls.appendChild(b);
  }
  search.addEventListener('input', apply);
  const clear = () => { kind = ''; search.value = ''; apply(); };
  reset.addEventListener('click', () => { clear(); search.focus(); });
  const modes = el('div', 'pl-modes');
  const grid = button('', 'pl-grid-icon'), list = button('', 'pl-list-icon');
  const scope = root.parentNode;
  const menu = scope.querySelector('.pl-tools');
  menu?.addEventListener('keydown', event => {
    if (event.key === 'Escape' && menu.open) {
      menu.open = false;
      menu.querySelector('summary').focus();
    }
  });
  menu?.addEventListener('click', event => {
    if (event.target.closest('button')) menu.open = false;
  });
  menu?.addEventListener('focusout', event => {
    if (event.relatedTarget && !menu.contains(event.relatedTarget)) menu.open = false;
  });
  search.addEventListener('keydown', event => {
    if (event.key === 'Escape') {
      search.value = '';
      apply();
      event.preventDefault();
    }
  });
  function layout(compact) {
    scope.classList.toggle('pl-compact', compact);
    grid.setAttribute('aria-pressed', String(!compact));
    list.setAttribute('aria-pressed', String(compact));
  }
  for (const [b, key] of [[grid, 'plg_lib_grid'], [list, 'plg_lib_list']]) {
    const title = t(key);
    b.setAttribute('data-i18n-aria-label', key);
    b.setAttribute('data-i18n-title', key);
    b.setAttribute('aria-label', title);
    b.title = title;
    b.addEventListener('click', () => layout(b === list));
    modes.appendChild(b);
  }
  layout(false);
  const tools = el('div', 'pl-toolbar');
  tools.append(controls, search, modes);
  root.textContent = '';
  root.append(tools, none);
  apply();
  return (grid, items = [], reset = false) => {
    entries = grid ? [...grid.querySelectorAll('.pl-card')].map((card, i) => ({
      card, info: pluginInfo(items[i]),
    })) : [];
    root.hidden = !entries.length;
    if (reset) clear();
    else apply();
  };
}

// The profile is a view of the existing card. Keep a single copy of each
// control, with the owning app's checks, confirmation and event handlers.
function profile(facts, extra, p, kind, installed, t) {
  const about = el('div', 'pl-about');
  about.appendChild(el('h4', '', t('plg_lib_about')));
  about.appendChild(el('code', '', clean(p.id)));
  if (installed && kind === 'device' && p.running === true && p.enabled !== false && counter(p.pid) && p.pid > 0) {
    about.appendChild(el('div', '', t('plg_status_running').replace('{pid}', String(p.pid))));
  }
  const author = clean(p.author) || clean(p.manifest?.author);
  if (author) about.appendChild(el('div', '', author));
  const specs = el('dl', 'pl-specs');
  for (const [key, value] of pluginFacts(p, installed)) {
    const row = el('div');
    row.append(el('dt', '', t('plg_lib_' + key)), el('dd', '', value === '' ? t('unknown') : value));
    specs.appendChild(row);
  }
  if (specs.firstChild) about.appendChild(specs);
  facts.appendChild(about);
  if (extra && installed) {
    const manage = el('div', 'pl-manage');
    manage.append(el('h4', '', t('plg_lib_manage')), extra);
    const removal = extra.querySelector('.btn-plugin-uninstall, .btn-danger');
    const developer = extra.querySelector('.btn-plugin-pull-dev');
    if (removal || developer) {
      const advanced = el('details', 'pl-advanced');
      advanced.appendChild(el('summary', '', t('plg_lib_advanced')));
      if (developer) advanced.appendChild(developer);
      if (removal) advanced.append(el('p', '', t('plg_lib_remove')), removal);
      manage.appendChild(advanced);
    }
    facts.appendChild(manage);
  } else if (extra) {
    about.appendChild(extra);
  }
  // Only labels, never configuration, IR data, button bindings or commands to run.
  const commands = (p.device_definition ?? p.manifest?.device_definition)?.default_commands;
  const input = p.remote_definition ?? p.manifest?.remote_definition;
  const buttons = input?.buttons;
  const aliases = input?.mapper?.version === 1 ? input.mapper.labels : null;
  const names = kind === 'device' && Array.isArray(commands) ? commands.map(c => clean(c?.name))
    : kind === 'remote' && record(buttons) ? Object.values(buttons).map(clean) : [];
  const labels = names.filter(Boolean);
  if (labels.length) {
    const section = el('div', 'pl-supported');
    const key = kind === 'remote' ? 'plg_lib_buttons' : 'plg_lib_commands';
    section.appendChild(el('h4', '', t(key)));
    const list = el('ul', 'pl-chips');
    const add = name => {
      const alias = kind === 'remote' && record(aliases) && Object.hasOwn(aliases, name) ? clean(aliases[name]) : '';
      const display = name.replace(/([a-z])([A-Z])/g, '$1 $2').replace(/^./, c => c.toUpperCase());
      const chip = el('li', '', alias || display);
      chip.title = name;
      list.appendChild(chip);
    };
    labels.slice(0, 10).forEach(add);
    section.appendChild(list);
    if (labels.length > 10) {
      const more = button(t('plg_lib_show_all') + ' (' + labels.length + ')', 'pl-button');
      more.addEventListener('click', () => {
        labels.slice(10).forEach(add);
        more.remove();
        list.tabIndex = -1;
        list.focus();
      });
      section.appendChild(more);
    }
    facts.appendChild(section);
  }
}

// Both renderers provide the actions and warnings; only the face and the
// disclosure are shared. All catalog text goes through textContent.
export function presentCard(card, p, installed, t) {
  const { title, art, kind } = pluginInfo(p);
  const hero = el('div', 'pl-art pl-' + art);
  const pending = installed && p.update_pending === true;
  if (pending) {
    // A mismatched settings receipt needs recovery, never a fresh install,
    // removal or an attempt to start a possibly incompatible package.
    card.querySelector('.pl-primary')?.remove();
    card.querySelector('.pl-extra')?.remove();
  }
  const primary = card.querySelector('.pl-primary');
  const extra = card.querySelector('.pl-extra');
  const status = p.enabled === false ? 'disabled' : p.running === true ? 'running'
    : p.running === false ? 'stopped' : 'unknown';
  if (installed) {
    const label = status === 'running' ? t('plg_lib_running') : status === 'disabled'
      ? t('plg_status_disabled') : status === 'stopped' ? t('plg_status_stopped') : t('unknown');
    hero.appendChild(el('span', 'pl-status pl-' + status, label));
  }
  const copy = el('div', 'pl-copy');
  const top = el('div', 'pl-name');
  const version = clean(p.version);
  top.appendChild(el('h3', '', title));
  if (version) top.appendChild(el('span', '', /^v/i.test(version) ? version : 'v' + version));
  copy.appendChild(top);
  if (clean(p.description)) copy.appendChild(el('p', 'pl-description', p.description));
  const meta = el('div', 'pl-meta');
  const cat = kind === 'remote' ? t('plg_lib_remote') : kind === 'device' ? t('plg_lib_device') : '';
  if (cat) meta.appendChild(el('span', 'pl-kind pl-kind-' + kind, cat));
  const disk = installed ? showBytes(p.size_bytes) || clean(p.size_formatted) : '';
  if (disk) meta.appendChild(el('span', '', disk));
  if (meta.firstChild) copy.appendChild(meta);
  const actions = el('div', 'pl-actions');
  const expand = button(t('plg_lib_details'), 'pl-button pl-more');
  expand.setAttribute('aria-expanded', 'false');
  const facts = el('div', 'pl-facts');
  facts.hidden = true;
  if (extra) facts.appendChild(extra);
  let built = false;
  const setOpen = open => {
    if (open && !built) {
      profile(facts, extra, p, kind, installed, t);
      built = true;
    }
    facts.hidden = !open;
    card.classList.toggle('pl-open', open);
    expand.textContent = open ? t('plg_lib_back') : t('plg_lib_details');
    expand.setAttribute('aria-expanded', String(open));
    expand.setAttribute('aria-label', expand.textContent + ' · ' + title);
  };
  setOpen(false);
  function toggle() {
    const opening = facts.hidden;
    setOpen(opening);
    if (!opening) {
      const advanced = facts.querySelector('.pl-advanced');
      if (advanced) advanced.open = false;
    }
    // Restore keyboard focus to the same card after returning to a filtered list.
    expand.focus({ preventScroll: true });
    const sticky = document.querySelector('.console-top')?.offsetHeight || 0;
    const banner = opening && card.clientWidth > 720 && card.closest('.pl-library')?.querySelector('.pl-capacity');
    const anchor = banner && !banner.hidden ? banner : card;
    anchor.style.scrollMarginTop = (sticky + 14) + 'px';
    anchor.scrollIntoView?.({ block: 'start' });
  }
  expand.addEventListener('click', toggle);
  card.addEventListener('keydown', event => {
    if (event.key === 'Escape' && !facts.hidden) {
      event.preventDefault();
      toggle();
    }
  });
  actions.appendChild(expand);
  if (primary) actions.appendChild(primary);
  card.append(hero, copy);
  if (pending || (installed && p.compatible === false && clean(p.incompatible_reason))) {
    copy.appendChild(el('span', 'pl-warning', clean(p.incompatible_reason) || t('plg_lib_unconfirmed')));
  }
  card.append(actions, facts);
}
