// System Administration View (Dashboard, Disk, Logs, Services, Reboot, Updates)
import { h } from '../../utils/dom.js';
import { api } from '../../api/index.js';
import { t } from '../../i18n/index.js';
import { toast } from '../../components/toast.js';
import { confirm } from '../../components/confirm.js';
import { DEFAULT_OTA_URL, setOtaSource } from '../../utils/update_source.js';

export function createView() {
  const container = h('div', { className: 'setup-subview-system', style: { display: 'flex', flexDirection: 'column', gap: '16px' } });

  // System Dashboard Card
  const statsCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('system_dashboard', 'System Dashboard') }),
      h('button', {
        className: 'btn btn-secondary btn-sm',
        text: t('refresh', 'Refresh'),
        onclick: () => loadSystemInfo(),
      }),
    ]),
    h('div', { id: 'sys-stats-content', className: 'text-dim', text: t('loading_stats', 'Loading stats...') }),
  ]);

  // Services Card
  const servicesCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('services', 'Hardware Services') }),
    ]),
    h('div', { id: 'sys-services-content', style: { display: 'flex', flexDirection: 'column', gap: '10px' } }),
  ]);

  // Hub Light Card
  const ledSelect = h('select', {
    className: 'form-select',
    onchange: async (e) => {
      try {
        await api.saveSettings({ led_mode: e.target.value });
        toast.success(t('front_led_saved', 'Hub light saved'));
      } catch (err) {
        toast.error(err.message);
      }
    },
  }, [
    h('option', { value: 'green', text: t('color_green', 'Green') }),
    h('option', { value: 'amber', text: t('color_amber', 'Amber') }),
    h('option', { value: 'red', text: t('color_red', 'Red') }),
    h('option', { value: 'off', text: t('front_led_off', 'Off') }),
  ]);
  const ledCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('front_led', 'Hub Front LED') }),
    ]),
    h('div', { className: 'text-dim', style: { fontSize: '12px', marginBottom: '10px' }, text: t('front_led_desc', "Colour of the Hub's front light while it runs normally. It flashes green while pairing a remote, alternates red and green while updating RF firmware, and flashes red slowly when either fails.") }),
    ledSelect,
  ]);

  // Update Source Card: the Hub's update_repo setting (empty = official source)
  const repoInput = h('input', { className: 'form-control', type: 'url', placeholder: DEFAULT_OTA_URL });
  const repoCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('update_source', 'Update Source') }),
    ]),
    h('div', { className: 'text-dim', style: { fontSize: '12px', marginBottom: '10px' }, text: t('update_source_desc', 'Where the Hub downloads updates, remote firmware and Ethernet drivers. Leave empty for the official source.') }),
    h('div', { style: { display: 'flex', gap: '8px' } }, [
      repoInput,
      h('button', {
        className: 'btn btn-secondary',
        text: t('save', 'Save'),
        onclick: async () => {
          const clean = repoInput.value.trim().replace(/\/+$/, '');
          const stored = clean === DEFAULT_OTA_URL ? '' : clean;
          try {
            await api.saveSettings({ update_repo: stored });
            setOtaSource(stored);
            repoInput.value = stored;
            toast.success(t('update_source_saved', 'Update source saved'));
          } catch (err) {
            toast.error(err.message);
          }
        },
      }),
    ]),
  ]);

  // USB Storage Card: the Hub's data and cache on a USB stick (Linux 6.18 system)
  const usbStatus = h('div', { className: 'text-dim', style: { marginBottom: '8px' } });
  const usbActions = h('div', { style: { display: 'flex', gap: '8px', flexWrap: 'wrap' } });
  const usbCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('usb_storage_title', 'USB Storage') }),
    ]),
    h('div', { className: 'text-dim', style: { fontSize: '12px', marginBottom: '10px' }, text: t('usb_storage_desc', "A USB stick (on a USB hub cable at the Hub's port) can hold all of the Hub's data and cache: settings, icons and plugins, with room to spare. The Hub then needs the stick: without it, it starts in rescue mode only (Wi-Fi and SSH, no remote control). The USB port stays in host mode, so the USB Wi-Fi setup from a PC is not available.") }),
    usbStatus,
    usbActions,
  ]);
  let usbPoll = null;
  async function loadUsbStorage() {
    clearTimeout(usbPoll);
    let st;
    try {
      st = await api.getUsbStorage();
    } catch (e) {
      usbStatus.textContent = t('error_msg', 'Error: {error}', { error: e.message });
      return;
    }
    usbActions.innerHTML = '';
    if (st.busy) {
      usbStatus.textContent = t('usb_storage_busy', 'Working...');
      usbPoll = setTimeout(loadUsbStorage, 2000);
      return;
    }
    const mb = (kb) => Math.round((kb || 0) / 1024);
    const button = (label, run) => {
      const btn = h('button', {
        className: 'btn btn-secondary btn-sm',
        text: label,
        onclick: async () => {
          btn.disabled = true;
          try {
            await run();
          } catch (err) {
            toast.error(err.message);
          }
          loadUsbStorage();
        },
      });
      usbActions.appendChild(btn);
    };
    const disable = async () => {
      const ok = await confirm.ask({
        title: t('usb_storage_title', 'USB Storage'),
        message: t('usb_storage_disable_confirm', 'Use the flash again from the next restart? It holds the data as they were when the stick was set up: later changes stay on the stick only.'),
        danger: true,
      });
      if (ok) await api.usbStorageAction('disable');
    };
    let text;
    if (st.mode === 'usb') {
      text = t('usb_storage_mode_usb', 'Data and cache are on the USB stick {device}: {free} MB free of {total} MB.', { device: st.device, free: mb(st.free_kb), total: mb(st.total_kb) });
      button(t('usb_storage_disable_btn', 'Back to flash'), disable);
    } else if (st.mode === 'usb-missing') {
      text = t('usb_storage_mode_missing', "The USB stick with the Hub's data is missing: the Hub runs in rescue mode. Plug the stick in and restart the Hub.");
      button(t('usb_storage_disable_btn', 'Back to flash'), disable);
    } else {
      text = t('usb_storage_mode_flash', "Data and cache are on the Hub's flash.");
      for (const d of st.disks || []) {
        const vars = { device: d.device, size: mb(d.size_kb) };
        button(t('usb_storage_setup_btn', 'Use {device} ({size} MB) for data and cache', vars), async () => {
          const ok = await confirm.ask({
            title: t('usb_storage_title', 'USB Storage'),
            message: t('usb_storage_setup_confirm', "Erase {device} ({size} MB) and move the Hub's data and cache onto it? Everything on the stick is lost. The Hub restarts.", vars),
            danger: true,
          });
          if (ok) await api.usbStorageAction('setup', { device: d.device, confirm: true });
        });
      }
      if (!(st.disks || []).length) text += ' ' + t('usb_storage_scan_note', 'Looking for sticks switches the USB port to host mode: a USB connection to a PC stops.');
      button(t('usb_storage_scan_btn', 'Look for USB sticks'), () => api.usbStorageAction('scan'));
    }
    if (st.failed && st.message) text += ' ' + t('usb_storage_failed', 'Last action failed: {message}', { message: st.message });
    usbStatus.textContent = text;
  }

  // Maintenance & Reboot Card
  const actionsCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('system_actions', 'Maintenance') }),
    ]),
    h('div', { style: { display: 'flex', gap: '10px', flexWrap: 'wrap' } }, [
      h('button', {
        className: 'btn btn-secondary',
        text: t('check_update', 'Check for Updates'),
        onclick: async () => {
          try {
            toast.info(t('checking_update', 'Checking for update...'));
            const st = await api.checkUpdate(true);
            toast.success(st?.message || t('update_check_finished', 'Update check finished'));
          } catch (e) {
            toast.error(e.message);
          }
        },
      }),
      h('button', {
        className: 'btn btn-danger',
        text: `⚠️ ${t('reboot_hub', 'Reboot Hub')}`,
        onclick: async () => {
          const ok = await confirm.ask({
            title: t('reboot_hub', 'Reboot Hub'),
            message: t('confirm_reboot', 'Are you sure you want to reboot the Harmony Hub? All connections will be temporarily lost.'),
            danger: true,
          });
          if (ok) {
            try {
              await api.rebootHub();
              toast.warn(t('hub_rebooting', 'Hub is rebooting...'));
            } catch (e) {
              toast.error(e.message);
            }
          }
        },
      }),
    ]),
  ]);

  // Logs Card
  const logsCard = h('div', { className: 'card' }, [
    h('div', { className: 'card-header' }, [
      h('h3', { className: 'card-title', text: t('system_logs', 'Hub Logs') }),
      h('div', { style: { display: 'flex', gap: '8px' } }, [
        h('select', {
          id: 'log-source-select',
          className: 'form-select',
          style: { padding: '4px 8px', fontSize: '12px' },
          onchange: (e) => loadLogs(e.target.value),
        }, [
          // The sources GET /api/logs knows (same list as the legacy UI); MQTT logs to hub_daemon
          h('option', { value: 'daemon', text: 'hub_daemon' }),
          h('option', { value: 'btstack', text: 'hub_btstack' }),
          h('option', { value: 'rf', text: 'hub_rf' }),
          h('option', { value: 'network', text: t('log_source_network', 'Network Manager') }),
          h('option', { value: 'system', text: t('log_source_system', 'System / Kernel (logread)') }),
        ]),
        h('button', {
          className: 'btn btn-secondary btn-sm',
          text: t('refresh', 'Refresh'),
          onclick: () => {
            const sel = container.querySelector('#log-source-select');
            loadLogs(sel ? sel.value : 'daemon');
          },
        }),
      ]),
    ]),
    h('pre', {
      id: 'sys-logs-content',
      style: {
        background: 'rgba(0,0,0,0.5)',
        padding: '10px',
        borderRadius: 'var(--radius-sm)',
        fontSize: '11px',
        fontFamily: 'monospace',
        maxHeight: '260px',
        overflowY: 'auto',
        whiteSpace: 'pre-wrap',
        color: 'var(--text-muted)',
      },
      text: t('loading_logs', 'Loading logs...'),
    }),
  ]);

  async function loadSystemInfo() {
    const statsMount = container.querySelector('#sys-stats-content');
    if (!statsMount) return;

    try {
      const [disk, info, status, upd] = await Promise.all([
        api.getSystemDisk().catch(() => null),
        api.getSystemInfo().catch(() => null),
        api.getStatus().catch(() => null),
        api.getUpdateStatus().catch(() => null),
      ]);
      // the installed build (update-status "build"): a release, or a development build
      // (docs/DEV_BUILDS.md). The update channel is set in the legacy web UI.
      const b = upd?.build;
      const commit = (b?.commit || '?').slice(0, 12);
      const buildText = !b ? t('unknown', 'Unknown')
        : !b.dev ? t('installed_build_release', 'Release')
          : b.kind === 'pr' && b.pr ? t('installed_build_pr', 'Pull request #{pr} ({commit})', { pr: b.pr, commit })
            : b.kind === 'branch' && b.branch ? t('installed_build_branch', 'Branch {branch} ({commit})', { branch: b.branch, commit })
              : t('installed_build_nightly', 'Nightly build ({commit})', { commit });

      statsMount.innerHTML = '';
      const grid = h('div', { style: { display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(180px, 1fr))', gap: '12px' } }, [
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('firmware_version', 'Firmware Version') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' }, text: info?.version || status?.version || t('version_custom', 'Custom') }),
        ]),
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('installed_build', 'Installed Build') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' }, text: buildText }),
        ]),
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('flash_free_space', 'Flash Free Space') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' }, text: disk ? `${disk.totalCombinedFreeMb} MB (${disk.totalCombinedMb} MB)` : t('unknown', 'Unknown') }),
        ]),
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('uptime', 'Uptime') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' }, text: info?.uptime || status?.uptime || t('status_active', 'Active') }),
        ]),
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('memory', 'Memory') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' },
            text: info?.mem_total_kb
              ? `${Math.round(Math.max(0, info.mem_total_kb - (info.mem_available_kb ?? info.mem_free_kb ?? 0)) / 1024)} / ${Math.round(info.mem_total_kb / 1024)} MB (${Math.round((Math.max(0, info.mem_total_kb - (info.mem_available_kb ?? info.mem_free_kb ?? 0)) * 100) / info.mem_total_kb)}%)`
              : t('unknown', 'Unknown')
          }),
        ]),
        h('div', { className: 'card', style: { margin: 0, padding: '10px' } }, [
          h('div', { className: 'card-sub', text: t('zram', 'ZRAM') }),
          h('div', { style: { fontSize: '15px', fontWeight: 'bold', marginTop: '4px' },
            text: (info?.zram_available || (info?.swap_total_kb > 0))
              ? (info?.swap_total_kb > 0
                  ? `${Math.round(Math.max(0, (info.swap_used_kb ?? (info.swap_total_kb - (info.swap_free_kb ?? info.swap_total_kb)))) / 1024)} / ${Math.round(info.swap_total_kb / 1024)} MB (${Math.round((Math.max(0, (info.swap_used_kb ?? (info.swap_total_kb - (info.swap_free_kb ?? info.swap_total_kb)))) * 100) / info.swap_total_kb)}%)`
                  : t('available', 'Available'))
              : t('not_available', 'Not available')
          }),
        ]),
      ]);

      statsMount.appendChild(grid);

    } catch (e) {
      statsMount.textContent = t('error_msg', 'Error: {error}', { error: e.message });
    }
  }

  async function loadServices() {
    const srvMount = container.querySelector('#sys-services-content');
    if (!srvMount) return;

    try {
      const srv = await api.getServices().catch(() => ({ rf: true, bt: true }));
      srvMount.innerHTML = '';

      const createSrvRow = (name, key, toggleFn, enabled) => {
        return h('div', {
          style: { display: 'flex', alignItems: 'center', justifyContent: 'space-between', padding: '8px 12px', background: 'rgba(0,0,0,0.2)', borderRadius: 'var(--radius-sm)' },
        }, [
          h('span', { style: { fontWeight: '600', fontSize: '13px' }, text: name }),
          h('button', {
            className: `btn btn-sm ${enabled ? 'btn-primary' : 'btn-secondary'}`,
            text: enabled ? t('enabled', 'Enabled') : t('disabled', 'Disabled'),
            onclick: async () => {
              try {
                await toggleFn(!enabled);
                toast.success(t('service_toggled', '{name} toggled', { name }));
                loadServices();
              } catch (e) {
                toast.error(e.message);
              }
            },
          }),
        ]);
      };

      const settings = await api.getSettings().catch(() => ({}));
      srvMount.appendChild(createSrvRow(t('service_mdns', 'mDNS discovery (_harmony-ng._tcp)'), 'mdns', (en) => api.saveSettings({ mdns_enabled: en ? 1 : 0 }), settings.mdns_enabled !== false));
      srvMount.appendChild(createSrvRow(t('service_legacy', 'Logitech protocol compatibility (port 8088, no authentication)'), 'legacy', (en) => api.saveSettings({ legacy_enabled: en ? 1 : 0 }), Boolean(settings.legacy_enabled)));
      srvMount.appendChild(createSrvRow(t('service_rf', 'Harmony RF Transceiver (CC2544)'), 'rf', (en) => api.toggleRfService(en), srv.rf !== false));
      srvMount.appendChild(createSrvRow(t('service_bt', 'Bluetooth Stack (BT HID/UART)'), 'bt', (en) => api.toggleBtService(en), srv.bt !== false));
    } catch (e) {
      srvMount.textContent = t('error_loading_services', 'Error loading services: {error}', { error: e.message });
    }
  }

  /* Older settings use values the Hub still accepts; this is how the Hub shows each.
     The Hub shows any other value as green, so the select does too. */
  const LEGACY_LED_MODES = {
    always_on: 'green', always_off: 'off', orange: 'amber',
    flashing_slow: 'green', flashing_fast: 'green',
  };
  const LED_MODES = ['green', 'amber', 'red', 'off'];

  async function loadLedMode() {
    try {
      const st = await api.getSettings();
      const raw = String(st?.led_mode || 'green').toLowerCase();
      const mode = LEGACY_LED_MODES[raw] || raw;
      ledSelect.value = LED_MODES.includes(mode) ? mode : 'green';
      setOtaSource(st?.update_repo);
      repoInput.value = st?.update_repo || '';
    } catch (e) {
      ledSelect.value = 'green';
    }
  }

  async function loadLogs(source = 'daemon') {
    const logsMount = container.querySelector('#sys-logs-content');
    if (!logsMount) return;
    try {
      logsMount.textContent = t('loading_logs', 'Loading logs...');
      const logData = await api.getLogs(source);
      logsMount.textContent = typeof logData === 'string' ? logData : (logData?.logs || logData?.output || JSON.stringify(logData, null, 2));
      logsMount.scrollTop = logsMount.scrollHeight;
    } catch (e) {
      logsMount.textContent = t('error_fetching_logs', 'Error fetching logs: {error}', { error: e.message });
    }
  }

  container.appendChild(statsCard);
  container.appendChild(servicesCard);
  container.appendChild(ledCard);
  container.appendChild(repoCard);
  container.appendChild(usbCard);
  container.appendChild(actionsCard);
  container.appendChild(logsCard);

  loadSystemInfo();
  loadServices();
  loadLedMode();
  loadUsbStorage();
  loadLogs('daemon');

  return container;
}

export default createView;
