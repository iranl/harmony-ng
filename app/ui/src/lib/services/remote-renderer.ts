import type { Activity, Device, RemoteSlotMap } from './types';

/**
 * The remote's own drawing code compiled to WebAssembly (tools/remote_render, `build.sh --wasm`),
 * with its themes: the Hub serves them for its web UI, in the web root's `assets/`, so the app
 * does not carry a second copy (docs/UI_DESIGN.md section 16). It is imported only when a screen
 * preview opens: the first load and the app's other screens never fetch it.
 */

/** A view of the remote's screen: its activity list, an activity's buttons, the device list or one device. */
export type RemoteScreenView = 'activities' | 'commands' | 'devices' | 'device';

/** What `assets/remote_preview.js` exports (tools/remote_render/web/remote_preview.js). */
export interface RemotePreviewModule {
  loadHubRenderer(hubBaseUrl: string): Promise<unknown>;
  writeRemoteConfig(
    module: unknown,
    config: {
      activities: readonly Activity[];
      devices: readonly Device[];
      remoteMap: RemoteSlotMap;
    },
  ): unknown;
  loadTheme(module: unknown, name: string): Promise<boolean>;
  remoteActivityId(id: string): string;
  render(
    module: unknown,
    canvas: HTMLCanvasElement,
    state: {
      view: RemoteScreenView;
      select: number;
      active: string;
      theme: string;
      layout: string;
      fontSize: string;
      language: string;
      battery: number;
      minutes: number;
    },
  ): unknown;
}

export interface RemoteRenderer {
  preview: RemotePreviewModule;
  /** The WebAssembly module, with the Hub's stock icons loaded. */
  module: unknown;
}

export type PreviewImporter = (url: string) => Promise<RemotePreviewModule>;

// The Hub serves assets/ as immutable: the build's hash of the renderer files makes each new
// renderer a new URL, which its loader passes on to the WebAssembly and the themes. The app's
// content security policy runs scripts of its own origin only: a Hub elsewhere has no preview.
const previewUrl = (hubBaseUrl: string) =>
  new URL(
    `${hubBaseUrl.replace(/\/+$/, '')}/assets/remote_preview.js?v=${__REMOTE_RENDERER_VERSION__}`,
    document.baseURI,
  ).href;

const importPreview: PreviewImporter = (url) => import(/* @vite-ignore */ url);

const loaded = new Map<string, Promise<RemoteRenderer | null>>();

/**
 * The renderer of the Hub at `hubBaseUrl` (empty: the Hub that serves the app), with its stock
 * icons, loaded once per Hub; null when it could not be loaded (the page then says so).
 */
export function loadRemoteRenderer(
  hubBaseUrl: string,
  importer: PreviewImporter = importPreview,
): Promise<RemoteRenderer | null> {
  let renderer = loaded.get(hubBaseUrl);
  if (!renderer) {
    renderer = (async () => {
      const preview = await importer(previewUrl(hubBaseUrl));
      return { preview, module: await preview.loadHubRenderer(hubBaseUrl) };
    })().catch(() => {
      // A later opening tries again: the Hub may have been out of reach.
      loaded.delete(hubBaseUrl);
      return null;
    });
    loaded.set(hubBaseUrl, renderer);
  }
  return renderer;
}
