import { installRelease } from '../../../../web-shared/plugin_update.mjs';
import { libraryFilter, presentCard, sameConnection, summary } from '../../../../web-shared/plugin_library.mjs';
// Plugins & Marketplace Setup View for Harmony Remote v3
import { h } from '../../utils/dom.js';
import { api } from '../../api/index.js';
import { t } from '../../i18n/index.js';
import { toast } from '../../components/toast.js';
import { confirm } from '../../components/confirm.js';
import { createModal } from '../../components/modal.js';

/* a older than b (x.y.z, a leading v ignored) */
function versionOlder(a, b) {
  const parse = (v) => String(v).replace(/^v/, '').split('.').map(n => parseInt(n, 10) || 0);
  const x = parse(a), y = parse(b);
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    if ((x[i] || 0) !== (y[i] || 0)) return (x[i] || 0) < (y[i] || 0);
  }
  return false;
}

export function createView() {
  const container = h('div', { className: 'setup-subview-plugins pl-library' });

  let activeTab = 'installed'; // 'installed' | 'marketplace' | 'repositories'
  let installedPlugins = [];
  let bundled = [];
  let marketplacePlugins = [];
  let repositories = [];
  let renderRequest;
  let loadError = '';
  let marketplaceStale = false;

  // A failed action says so; without it the click did nothing visible
  async function runAction(fn, failKey, failText) {
    try {
      await fn();
    } catch (err) {
      toast.error(t(failKey, failText, { error: err.message }));
    }
    renderContent();
  }

  // Only http(s) links from a catalog: a javascript: homepage ran in the page
  function safeHttpUrl(u) {
    try {
      const url = new URL(String(u));
      return (url.protocol === 'https:' || url.protocol === 'http:') ? url.href : '';
    } catch {
      return '';
    }
  }

  const tabContainer = h('div', { className: 'pl-tabs' });
  const contentContainer = h('div', {});
  const hubInfo = h('div', { className: 'pl-capacity', hidden: true });
  const filter = h('div', { hidden: true });
  const tools = h('details', { className: 'pl-tools' }, [
    h('summary', { className: 'pl-button', text: t('plg_lib_tools') }),
    h('div', {}, [
      h('button', { className: 'pl-button', text: t('plg_upload_btn'), onclick: () => openUploadModal() }),
      h('button', { className: 'pl-button', text: t('plg_dev_download_btn'), onclick: () => openDevDownloadModal() }),
    ]),
  ]);
  container.appendChild(h('div', { className: 'pl-heading' }, [
    h('h2', { text: t('plg_lib_title') }),
    h('button', { className: 'pl-button', text: t('refresh'), onclick: () => renderContent(true) }),
    tools,
  ]));
  container.append(hubInfo, tabContainer, filter, contentContainer);
  const updateFilter = libraryFilter(filter, t);

  function renderTabs() {
    tabContainer.innerHTML = '';
    const tabs = [
      { id: 'installed', label: t('plg_tab_installed_short', 'Installed') },
      { id: 'marketplace', label: t('plg_tab_marketplace_short', 'Marketplace') },
      { id: 'repositories', label: t('plg_tab_repositories_short', 'Repositories') }
    ];

    tabs.forEach(tab => {
      const isActive = tab.id === activeTab;
      const btn = h('button', {
        'aria-pressed': String(isActive),
        text: tab.label,
        onclick: () => {
          if (activeTab !== tab.id) updateFilter(null, [], true);
          activeTab = tab.id;
          for (const b of tabContainer.children) b.setAttribute('aria-pressed', String(b === btn));
          renderContent();
        }
      });
      tabContainer.appendChild(btn);
    });
  }

  async function renderContent(forceReload = false) {
    const request = renderRequest = {};
    const hub = api.hub;
    const connected = sameConnection(api);
    const current = () => request === renderRequest && connected();
    hubInfo.hidden = true;
    updateFilter(null);
    loadError = '';
    contentContainer.textContent = t('loading');
    try {
      const inventory = await api.getPlugins();
      if (!current()) return;
      const items = Array.isArray(inventory) ? inventory : inventory?.plugins;
      if (inventory?.ok === false || !Array.isArray(items)) throw new Error(t('unknown'));
      const valid = p => p && typeof p.id === 'string' && p.id;
      installedPlugins = items.filter(valid);
      bundled = Array.isArray(inventory.bundled) ? inventory.bundled : [];
      summary(hubInfo, inventory, hub?.name, t, api, current);
      if (activeTab === 'marketplace') {
        const result = await api.getPluginMarketplace(forceReload || marketplaceStale);
        if (!current()) return;
        if (result?.ok === false) throw new Error(t('unknown'));
        marketplaceStale = false;
        const catalog = Array.isArray(result) ? result : result?.marketplace ?? result?.plugins;
        marketplacePlugins = Array.isArray(catalog) ? catalog.filter(valid) : [];
      } else if (activeTab === 'repositories') {
        const result = await api.getPluginRepositories();
        if (!current()) return;
        const urls = Array.isArray(result) ? result : result?.repositories;
        repositories = Array.isArray(urls) ? urls.filter(u => typeof u === 'string') : [];
      }
    } catch (e) {
      if (!current()) return;
      loadError = e.message || t('unknown');
    }
    contentContainer.textContent = '';
    if (loadError) {
      contentContainer.appendChild(h('div', { className: 'card error', role: 'alert', text: t('plg_load_failed', 'Failed to load plugins: {error}', { error: loadError }) }));
      return;
    }
    if (activeTab === 'installed') {
      renderInstalledView();
    } else if (activeTab === 'marketplace') {
      renderMarketplaceView();
    } else if (activeTab === 'repositories') {
      renderRepositoriesView();
    }
    return installedPlugins;
  }

  function renderInstalledView() {
    const list = h('div', { className: 'pl-grid' });

    const bdRemote = 'ps3-bd-remote';
    const canRestore = bundled.includes(bdRemote) && !installedPlugins.some(p => p.id === bdRemote);
    if (canRestore) {
      list.appendChild(h('button', {
        className: 'btn btn-primary',
        text: t('plg_restore_ps3_remote', 'Restore PS3 Blu-ray remote support'),
        onclick: () => runAction(async () => {
          await api.restoreBundledPlugin(bdRemote);
        }, 'plg_action_failed', 'Action failed: {error}')
      }));
    }
    if (installedPlugins.length === 0 && !canRestore) {
      list.appendChild(h('div', { className: 'text-dim', style: { padding: '12px' }, text: t('plg_none_installed', 'No plugins installed yet. Explore the Community Marketplace to add device integrations.') }));
    } else {
      installedPlugins.forEach(p => {
        const isEnabled = p.enabled !== false;
        const item = h('article', { className: 'pl-card' }, [
          h('div', { className: 'pl-extra pl-controls' }, [
            h('button', {
              className: `btn btn-sm ${isEnabled ? 'btn-secondary' : 'btn-primary'}`,
              text: isEnabled ? t('plg_disable', 'Disable') : t('plg_enable', 'Enable'),
              onclick: () => runAction(async () => {
                await api.pluginAction(p.id, isEnabled ? 'disable' : 'enable');
                toast.info(isEnabled ? t('plg_toast_disabled', 'Plugin {id} disabled', { id: p.id }) : t('plg_toast_enabled', 'Plugin {id} enabled', { id: p.id }));
              }, 'plg_action_failed', 'Action failed: {error}')
            }),
            isEnabled && h('button', {
              className: 'btn btn-secondary btn-sm',
              text: t('plg_restart', 'Restart'),
              onclick: () => runAction(async () => {
                await api.pluginAction(p.id, 'restart');
                toast.success(t('plg_restarted', 'Restarted {name}', { name: p.name || p.id }));
              }, 'plg_restart_failed', 'Restart failed: {error}')
            }),
            h('button', {
              className: 'btn btn-danger btn-sm',
              text: t('plg_uninstall', 'Uninstall'),
              onclick: async () => {
                const ok = await confirm.ask({
                  title: t('plg_uninstall_title', 'Uninstall Plugin'),
                  message: t('plg_uninstall_confirm', "Uninstall '{name}'? This deletes the plugin’s saved settings and pairing data. You may need to pair again.", { name: p.name || p.id }),
                  confirmText: t('plg_uninstall', 'Uninstall'),
                  danger: true
                });
                if (ok) {
                  try {
                    const res = await api.uninstallPlugin(p.id);
                    if (res && res.error) {
                      toast.error(t('plg_cannot_uninstall', 'Cannot uninstall: {error}', { error: res.error }));
                    } else {
                      toast.success(t('plg_uninstalled', 'Uninstalled {name}', { name: p.name || p.id }));
                      renderContent();
                    }
                  } catch (err) {
                    toast.error(t('plg_cannot_uninstall', 'Cannot uninstall: {error}', { error: err.message }));
                  }
                }
              }
            }),
          ]),
        ]);
        presentCard(item, p, true, t);
        list.appendChild(item);
      });
    }

    contentContainer.appendChild(list);
    updateFilter(list, installedPlugins);
  }

  function renderMarketplaceView() {
    const connected = sameConnection(api);
    const grid = h('div', { className: 'pl-grid' });

    if (marketplacePlugins.length === 0) {
      grid.appendChild(h('div', { className: 'text-dim', style: { padding: '12px' }, text: t('plg_market_empty', 'No plugins found in configured repositories.') }));
    } else {
      marketplacePlugins.forEach(p => {
        const installed = installedPlugins.find(ip => ip.id === p.id);
        const pending = installed?.update_pending === true;
        const reason = pending ? installed.incompatible_reason || t('plg_lib_unconfirmed') : p.incompatible_reason;
        // only a newer catalog release is an update, never an older one
        // or the same version built for this Hub's platform: an installed plugin the Hub does not
        // start (compatible false: built for the other platform) takes this Hub's build without
        // a version bump
        const hasUpdate = installed && p.version && ((installed.version && versionOlder(installed.version, p.version))
          || (installed.compatible === false && p.compatible !== false));

        const cardItem = h('article', { className: 'pl-card' }, [
          h('div', { className: 'pl-extra' }, [
            safeHttpUrl(p.homepage) && h('a', {
              href: safeHttpUrl(p.homepage),
              target: '_blank',
              rel: 'noopener noreferrer',
              text: t('plg_view_docs', 'View Documentation / Source →')
            }),
          ]),
          // min_harmony_version above this Hub's: no install or update (the Hub refuses it too)
          pending || p.compatible === false ? h('div', { className: 'pl-primary' }, [
            installed && h('span', { className: 'badge badge-success', style: { padding: '6px 12px' }, text: t('plg_installed_badge', 'Installed') }),
            h('span', {
              className: 'badge badge-warning',
              style: { padding: '6px 12px' },
              title: reason || '',
              text: reason || t('plg_needs_version', 'Needs Harmony-NG {version}', { version: String(p.min_harmony_version || '').replace(/^v/, '') }),
            }),
          ]) : h('div', { className: 'pl-primary' }, [
            installed && !hasUpdate && h('span', { className: 'badge badge-success', style: { padding: '6px 12px' }, text: t('plg_installed_badge', 'Installed') }),
            hasUpdate && h('button', {
              className: 'btn btn-accent btn-sm',
              text: t('plg_update_btn', 'Update (v{version})', { version: p.version }),
              onclick: event => connected() && !event.currentTarget?.disabled && installFromRepo(p, event.currentTarget)
            }),
            !installed && h('button', {
              className: 'btn btn-primary btn-sm',
              text: t('plg_install', 'Install'),
              onclick: event => connected() && !event.currentTarget?.disabled && installFromRepo(p, event.currentTarget)
            })
          ])
        ]);
        presentCard(cardItem, p, false, t);
        grid.appendChild(cardItem);
      });
    }

    contentContainer.appendChild(grid);
    updateFilter(grid, marketplacePlugins);
  }

  function renderRepositoriesView() {
    const card = h('div', { className: 'card' }, [
      h('div', { className: 'card-header' }, [
        h('div', {}, [
          h('h3', { className: 'card-title', text: t('plg_repos_title', 'Configured Repositories') }),
          h('div', { className: 'text-dim', style: { fontSize: '12px' }, text: t('plg_repos_desc', 'Sources used to discover and update community plugins') }),
        ]),
        h('button', {
          className: 'btn btn-primary btn-sm',
          text: t('plg_add_repo_btn', '+ Add Repository'),
          onclick: () => openAddRepoModal(),
        }),
      ]),
    ]);

    const list = h('div', { style: { display: 'flex', flexDirection: 'column', gap: '8px' } });

    repositories.forEach(repoUrl => {
      const item = h('div', {
        className: 'card',
        style: {
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          padding: '12px',
          margin: 0,
          background: 'var(--bg-surface)'
        }
      }, [
        h('div', { style: { wordBreak: 'break-all', fontFamily: 'monospace', fontSize: '13px' }, text: repoUrl }),
        h('button', {
          className: 'btn btn-danger btn-sm',
          text: t('plg_remove', 'Remove'),
          onclick: () => runAction(async () => {
            await api.updatePluginRepositories('remove', repoUrl);
            marketplaceStale = true;
            toast.info(t('plg_repo_removed', 'Repository removed'));
          }, 'plg_repo_remove_failed', 'Failed to remove repository: {error}')
        })
      ]);
      list.appendChild(item);
    });

    card.appendChild(list);
    contentContainer.appendChild(card);
  }

  async function installFromRepo(plugin, button) {
    if (!plugin.download_url) {
      toast.error(t('plg_no_download_url', 'Plugin manifest has no download_url'));
      return;
    }
    const current = sameConnection(api);
    if (button) button.disabled = true;
    toast.info(t('plg_installing', 'Installing {name}...', { name: plugin.name }));
    try {
      const relayed = await installRelease(api, plugin, {
        current, t, previous: installedPlugins,
        fallback: () => toast.info(t('plg_proxy_try')),
        refresh: () => renderContent(),
      });
      toast.success(t(relayed ? 'plg_install_ok_proxy' : 'plg_install_ok', '', { name: plugin.name }));
    } catch (err) {
      if (current()) toast.error(t('plg_install_failed_generic', 'Failed to install plugin: {error}', { error: err.message }));
    } finally {
      if (button) button.disabled = false;
    }
  }

  function openDevDownloadModal() {
    const urlInput = h('input', {
      type: 'text',
      className: 'form-input',
      placeholder: 'https://raw.githubusercontent.com/user/repo/main/plugins/my-plugin/manifest.json'  // i18n-ok: example URL
    });
    const content = h('div', { style: { display: 'flex', flexDirection: 'column', gap: '10px' } }, [
      h('div', { className: 'text-dim', text: t('plg_dev_intro', 'Enter a direct link to a raw GitHub manifest.json file or folder. All files listed in manifest will be downloaded directly to the Hub without packaging.') }),
      h('label', { className: 'form-label', text: t('plg_dev_url_label', 'Raw GitHub Manifest URL') }),
      urlInput,
    ]);

    createModal({
      title: t('plg_dev_title', 'Download Dev Plugin from GitHub'),
      content,
      actions: [
        { label: t('cancel', 'Cancel') },
        {
          label: t('plg_download_install', 'Download & Install'),
          variant: 'primary',
          onClick: async () => {
            const url = urlInput.value.trim();
            if (!url) {
              toast.warn(t('plg_enter_url', 'Please enter a valid URL'));
              return false;
            }
            toast.info(t('plg_dev_downloading', 'Downloading plugin files directly from repository...'));
            try {
              const res = await api.installPlugin(url, true);
              if (res && res.ok) {
                toast.success(t('plg_dev_installed', 'Dev plugin installed successfully!'));
                renderContent();
                return true;
              } else {
                toast.error(t('plg_install_error', 'Install error: {error}', { error: res?.error || res?.message || t('plg_failed', 'Failed') }));
                return false;
              }
            } catch (err) {
              toast.error(err.message);
              return false;
            }
          }
        }
      ]
    });
  }

  function openUploadModal() {
    const fileInput = h('input', { type: 'file', accept: '.tar.gz,.tgz', className: 'form-input' });
    const content = h('div', { style: { display: 'flex', flexDirection: 'column', gap: '10px' } }, [
      h('div', { className: 'text-dim', text: t('plg_upload_intro', 'Select a plugin archive (.tar.gz) from your computer to install directly on the Hub.') }),
      fileInput,
    ]);

    createModal({
      title: t('plg_upload_title', 'Upload Plugin Package'),
      content,
      actions: [
        { label: t('cancel', 'Cancel') },
        {
          label: t('plg_upload_install', 'Upload & Install'),
          variant: 'primary',
          onClick: async () => {
            const file = fileInput.files?.[0];
            if (!file) {
              toast.warn(t('plg_select_archive', 'Please select a .tar.gz file'));
              return false;
            }
            // the Hub refuses an archive over 1 MB (and a request over about 1.5 MB before reading it)
            if (file.size > 1024 * 1024) {
              toast.error(t('plg_upload_too_large', 'The plugin archive is larger than 1 MB, the most the Hub accepts'));
              return false;
            }
            toast.info(t('plg_uploading', 'Uploading {name}...', { name: file.name }));
            const reader = new FileReader();
            reader.onloadend = async () => {
              try {
                const b64 = reader.result.split(',')[1];
                // a local archive is a dev install: there is no published checksum for it
                const res = await api.installPlugin(b64, true);
                if (res && res.ok) {
                  toast.success(t('plg_uploaded', 'Plugin uploaded and installed!'));
                  renderContent();
                } else {
                  toast.error(t('plg_install_error', 'Install error: {error}', { error: res?.error || t('plg_failed', 'Failed') }));
                }
              } catch (e) {
                toast.error(e.message);
              }
            };
            reader.readAsDataURL(file);
            return true;
          }
        }
      ]
    });
  }

  function openAddRepoModal() {
    const urlInput = h('input', {
      type: 'text',
      className: 'form-input',
      placeholder: 'https://raw.githubusercontent.com/user/repo/main/repository.json'  // i18n-ok: example URL
    });
    const content = h('div', { style: { display: 'flex', flexDirection: 'column', gap: '10px' } }, [
      h('label', { className: 'form-label', text: t('plg_repo_url_label', 'Repository JSON URL') }),
      urlInput,
    ]);

    createModal({
      title: t('plg_add_repo_title', 'Add Plugin Repository'),
      content,
      actions: [
        { label: t('cancel', 'Cancel') },
        {
          label: t('plg_add', 'Add'),
          variant: 'primary',
          onClick: async () => {
            const url = urlInput.value.trim();
            if (!url) return false;
            try {
              await api.updatePluginRepositories('add', url);
            } catch (err) {
              toast.error(t('plg_repo_add_failed', 'Failed to add repository: {error}', { error: err.message }));
              return false;
            }
            marketplaceStale = true;
            toast.success(t('plg_repo_added', 'Repository added'));
            renderContent();
            return true;
          }
        }
      ]
    });
  }

  renderTabs();
  renderContent();

  return container;
}

export default createView;
