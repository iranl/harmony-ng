/**
 * The remote screen's state: whether it shows, the tool being opened and how the last one
 * started. The tools run in a terminal window (src-tauri/src/remote.rs): the window only opens
 * them, from the release folder of the install_hub.py it runs.
 */
import type { Backend, RemoteTool, ToolOpened } from './backend';
import { ti } from './i18n/index.svelte';
import { actionError, type ActionError } from './install.svelte';

/** The remote guide, for what the window does not say. */
export const REMOTE_GUIDE =
  'https://github.com/iranl/harmony-ng/blob/main/docs/FIRST_INSTALL_REMOTE.md';

export class Remotes {
  shown = $state(false);
  /** The tool whose terminal is being opened. */
  opening = $state<RemoteTool | null>(null);
  /** The last tool started, and how. */
  opened = $state<{ tool: RemoteTool; how: ToolOpened } | null>(null);
  /** Why the last tool did not start. */
  error = $state<ActionError | null>(null);

  readonly #backend: Backend;
  readonly #hubScript: () => string | null;

  /** `hubScript` gives the install_hub.py the window runs: its release folder has the tools. */
  constructor(backend: Backend, hubScript: () => string | null) {
    this.#backend = backend;
    this.#hubScript = hubScript;
  }

  show(): void {
    this.opened = null;
    this.error = null;
    this.shown = true;
  }

  hide(): void {
    this.shown = false;
  }

  /** Opens `tool` in a terminal window; one at a time. */
  async open(tool: RemoteTool): Promise<void> {
    if (this.opening !== null) return;
    this.opened = null;
    this.error = null;
    const hubScript = this.#hubScript();
    if (hubScript === null) {
      this.error = { code: 'script_missing', path: 'install_hub.py' };
      return;
    }
    this.opening = tool;
    try {
      const how = await this.#backend.openRemoteTool(tool, hubScript, ti('remote.close_terminal'));
      this.opened = { tool, how };
    } catch (error) {
      this.error = actionError(error);
    } finally {
      this.opening = null;
    }
  }

  async openGuide(): Promise<void> {
    await this.#backend.openUrl(REMOTE_GUIDE);
  }
}
