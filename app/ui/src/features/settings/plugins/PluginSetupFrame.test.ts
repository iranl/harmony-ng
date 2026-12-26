import { render, screen, waitFor } from '@testing-library/svelte';
import { describe, expect, it, vi } from 'vitest';
import { runningPlugin } from '../../../test/fixtures/plugins';
import { mockHubHttp } from '../../../test/mock-hub-http';
import PluginSetupFrame from './PluginSetupFrame.svelte';

describe('PluginSetupFrame', () => {
  it('renders a sandboxed iframe with allow-scripts only (no allow-same-origin)', () => {
    const http = mockHubHttp(
      async () => ({ ok: true }),
      async () => ({ ok: true }),
    );
    render(PluginSetupFrame, { http, plugin: runningPlugin, html: '<p>Hello</p>' });
    const frame = screen.getByTitle(runningPlugin.name) as HTMLIFrameElement;
    expect(frame.getAttribute('sandbox')).toBe('allow-scripts');
    expect(frame.getAttribute('srcdoc')).toBe('<p>Hello</p>');
  });

  it('ignores postMessage events from a different source', async () => {
    const post = vi.fn(async () => ({ ok: true }));
    const http = mockHubHttp(async () => ({}), post);
    render(PluginSetupFrame, { http, plugin: runningPlugin, html: '<p>Hello</p>' });

    window.dispatchEvent(
      new MessageEvent('message', {
        source: window,
        data: { id: '1', type: 'rpc', action: 'scan' },
      }),
    );

    await new Promise((r) => setTimeout(r, 20));
    expect(post).not.toHaveBeenCalled();
  });

  it('proxies rpc postMessage events from the iframe contentWindow', async () => {
    const post = vi.fn(async () => ({ ok: true, data: { found: 2 } }));
    const http = mockHubHttp(async () => ({}), post);
    render(PluginSetupFrame, { http, plugin: runningPlugin, html: '<p>Hello</p>' });

    const frame = screen.getByTitle(runningPlugin.name) as HTMLIFrameElement;
    const fakeWin = { postMessage: vi.fn() } as unknown as Window;
    Object.defineProperty(frame, 'contentWindow', { value: fakeWin, configurable: true });

    window.dispatchEvent(
      new MessageEvent('message', {
        source: fakeWin,
        data: { id: 'req-1', type: 'rpc', action: 'scan', params: { subnet: 'local' } },
      }),
    );

    await waitFor(() =>
      expect(fakeWin.postMessage).toHaveBeenCalledWith(
        { id: 'req-1', ok: true, data: { found: 2 } },
        '*',
      ),
    );
    expect(post).toHaveBeenCalledWith(
      `/api/plugins/${encodeURIComponent(runningPlugin.id)}/setup`,
      { action: 'scan', params: { subnet: 'local' }, timeout_ms: 10000 },
      expect.anything(),
    );
  });
});
