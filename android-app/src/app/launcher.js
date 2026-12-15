import { t, tf } from '../i18n.js';
import { escapeHtml, getActivityIconSvg, getRawDeviceIconSvg, isCustomIcon } from './app_icons_ui.js';

// Static line art, drawn in the tile's accent color. No images to fetch.
const drawings = {
  tv: '<rect x="11" y="12" width="74" height="46" rx="5"/><path d="M17 48l16-16 12 12 9-9 13 13M36 66h24M48 58v8"/><circle cx="62" cy="25" r="4"/>',
  film: '<path d="M16 30h64v30q0 5-5 5H21q-5 0-5-5ZM16 30l-3-11L75 4l3 11ZM26 27l7-13m10 9 7-13m10 9 7-13"/><path d="M43 39v17l14-8.5Z" fill="currentColor"/>',
  game: '<path d="M37 19h22C78 9 83 31 85 51Q87 73 69 56l-7-7H34l-7 7Q9 73 11 51C13 31 18 9 37 19Z"/><path d="M24 33h14m-7-7v14"/><circle cx="62" cy="36" r="2"/><circle cx="70" cy="29" r="2"/><path d="M44 40h8"/>',
  music: '<circle cx="46" cy="37" r="31"/><circle cx="46" cy="37" r="10"/><circle cx="46" cy="37" r="1"/><path d="M23 37a23 23 0 0 1 23-23M30 37a16 16 0 0 1 16-16M85 14v27L68 58m-4 4 7-7" />',
};

// Hub fields only select a built-in drawing. Only the fixed size enters its SVG.
function deviceArtwork(d) {
  const text = value => typeof value === 'string' ? value : '';
  return getRawDeviceIconSvg(text(d.type), text(d.manufacturer), text(d.model), text(d.icon), 24);
}

function artwork(a) {
  const type = [a.icon, a.type].join(' ').toLowerCase();
  const kind = /game|playstation|xbox|nintendo/.test(type) ? 'game'
    : /music|audio|radio/.test(type) ? 'music'
    : /movie|film|cinema|dvd|blu.?ray/.test(type) ? 'film'
    : /tv|television/.test(type) ? 'tv' : '';
  const art = kind && !isCustomIcon(a.icon)
    ? `<svg viewBox="0 0 96 74" width="90" height="70" fill="none" stroke="currentColor" stroke-width="3" stroke-linejoin="round" stroke-linecap="round">${drawings[kind]}</svg>`
    : getActivityIconSvg(a.icon, a.type, 54);
  return `<span class="activity-art ${kind}" aria-hidden="true">${art}</span>`;
}

function heading(key, target, manage) {
  return `<div class="launcher-heading"><h2>${t(key)}</h2>
    ${manage ? `<button type="button" data-manage="${target}" aria-label="${escapeHtml(t(key === 'activities' ? 'activities_setup' : 'devices_setup'))}">${t('card_footer_manage')}</button>` : ''}
  </div>`;
}

export function renderLauncher(container, app, activities) {
  const allDevices = app.inventory?.devices || [];
  const devices = allDevices.filter(d => !d.hideInDevicesTab);
  const manage = app.userRole !== 'user';
  const busy = Boolean(app.activitiesData.isTransitioning || app.wsProgress);
  container.innerHTML = `<div class="launcher">
    ${heading('activities', 'activities', manage)}
    ${activities.length ? `<div class="activity-tiles">${activities.map(a => {
      const name = a.name || a.label;
      const count = a.deviceIds?.length;
      const detail = count === 1 ? allDevices.find(d => d.id === a.deviceIds[0] && !d.hideInDevicesTab)?.name
        : count ? tf('count_devices', { count }) : '';
      return `<button type="button" class="btn-start-act-idle" data-act-id="${escapeHtml(a.id)}"
          aria-label="${escapeHtml(tf('start_activity_name', { name }))}" ${busy ? 'disabled' : ''}>
        ${artwork(a)}
        <span class="activity-caption"><span><strong>${escapeHtml(name)}</strong>
          ${detail ? `<small>${escapeHtml(detail)}</small>` : ''}</span><i aria-hidden="true"></i></span>
      </button>`;
    }).join('')}</div>` : app.activitiesRead ? `<div class="card muted">${t('no_activities_found')}</div>` : ''}
    ${devices.length || manage ? heading('devices', 'ir', manage) : ''}
    ${devices.length ? `<div class="device-shortcuts">${devices.map(d => `
      <button type="button" data-device="${escapeHtml(d.id)}">
        <span aria-hidden="true">${deviceArtwork(d)}</span>
        <strong>${escapeHtml(d.name)}</strong>
        <svg width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" aria-hidden="true"><path d="m6 3 5 5-5 5"/></svg>
      </button>`).join('')}</div>` : manage ? `<div class="card muted">${t(allDevices.length ? 'devices_all_hidden' : 'studio_no_devices_stored')}</div>` : ''}
  </div>`;

  container.firstElementChild.addEventListener('click', event => {
    const btn = event.target.closest('button');
    if (!btn || btn.disabled) return;
    if (btn.dataset.manage && app.userRole !== 'user') app.switchTab(btn.dataset.manage);
    else if (btn.dataset.device) {
      app.selectedDeviceId = btn.dataset.device;
      app.switchTab('control');
    } else if (btn.dataset.actId && !app.activitiesData.isTransitioning && !app.wsProgress) {
      app.startActivity(btn.dataset.actId);
    }
  });
}
