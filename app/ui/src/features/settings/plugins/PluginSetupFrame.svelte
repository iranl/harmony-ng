<script lang="ts">
  import Banner from '../../../lib/components/Banner.svelte';
  import { t } from '../../../lib/i18n/index.svelte';
  import type { HubHttpClient } from '../../../lib/services/http';
  import { callPluginSetup } from '../../../lib/services/plugins';
  import type { InstalledPlugin } from '../../../lib/services/types';
  import { isRecord } from '../../../lib/util/guards';
  import { errorMessage } from '../../../lib/util/errors';
  import { addDeviceHref } from './device-wizard';

  /**
   * Sandboxed iframe runner for plugin-bundled static HTML/JS setup pages.
   * Uses `sandbox="allow-scripts"` (no `allow-same-origin`) and `srcdoc`, so the plugin JS
   * runs in an opaque origin with no access to the Hub session token or cookies.
   * All Hub communication passes through a strict `postMessage` bridge.
   */
  interface Props {
    http: HubHttpClient;
    plugin: InstalledPlugin;
    html: string;
  }

  let { http, plugin, html }: Props = $props();
  let iframe = $state<HTMLIFrameElement | null>(null);
  let frameHeight = $state(420);
  let deviceReady = $state(false);

  function filterDeviceConfig(raw: unknown): Record<string, unknown> | null {
    if (!isRecord(raw)) return null;
    const declared = new Set(
      (plugin.device_definition?.config_fields ?? []).map((f) => f.key).filter(Boolean),
    );
    if (declared.size === 0) return null;
    const out: Record<string, unknown> = {};
    for (const [k, v] of Object.entries(raw)) {
      if (
        declared.has(k) &&
        (typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean')
      ) {
        out[k] = v;
      }
    }
    return Object.keys(out).length > 0 ? out : null;
  }

  function postBack(payload: Record<string, unknown>): void {
    iframe?.contentWindow?.postMessage(payload, '*');
  }

  $effect(() => {
    const onMessage = async (event: MessageEvent) => {
      if (!iframe || event.source !== iframe.contentWindow) return;
      const msg = event.data;
      if (!isRecord(msg) || typeof msg.type !== 'string') return;

      if (msg.type === 'resize' && typeof msg.height === 'number' && Number.isFinite(msg.height)) {
        frameHeight = Math.max(200, Math.min(2000, Math.round(msg.height)));
        return;
      }

      if (msg.type === 'save_device_config') {
        const filtered = filterDeviceConfig(msg.config);
        deviceReady = filtered !== null;
        if (msg.id !== undefined) {
          postBack({ id: msg.id, ok: filtered !== null, data: filtered ?? undefined });
        }
        return;
      }

      if (msg.type === 'rpc' && typeof msg.action === 'string' && msg.action) {
        const id = msg.id;
        const params = isRecord(msg.params) ? msg.params : undefined;
        const timeoutMs = typeof msg.timeoutMs === 'number' ? msg.timeoutMs : 10_000;
        try {
          const reply = await callPluginSetup(http, plugin.id, msg.action, params, timeoutMs);
          postBack({
            id,
            ok: reply.ok,
            ...(reply.reason ? { reason: reply.reason } : {}),
            ...(reply.data !== undefined ? { data: reply.data } : {}),
          });
        } catch (error) {
          postBack({ id, ok: false, reason: errorMessage(error) });
        }
      }
    };

    window.addEventListener('message', onMessage);
    return () => window.removeEventListener('message', onMessage);
  });
</script>

<div class="setup-frame-wrap">
  {#if deviceReady}
    <Banner tone="info" message={t('plugins.setup_device_ready')} />
    <a class="wizard-link" href={addDeviceHref(plugin.id)}>{t('plugins.add_device')}</a>
  {/if}
  <iframe
    bind:this={iframe}
    class="setup-frame"
    sandbox="allow-scripts"
    srcdoc={html}
    title={plugin.manifest?.setup?.title || plugin.name}
    style:height={`${frameHeight}px`}
  ></iframe>
</div>

<style>
  .setup-frame-wrap {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
  }

  .setup-frame {
    width: 100%;
    border: 1px solid var(--border);
    border-radius: var(--radius-card);
    background: var(--card);
  }

  .wizard-link {
    margin-inline-start: var(--space-2);
    color: var(--primary);
    font-weight: 500;
  }
</style>
