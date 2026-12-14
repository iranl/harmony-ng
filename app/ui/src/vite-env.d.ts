/// <reference types="svelte" />
/// <reference types="vite/client" />

interface ImportMetaEnv {
  /** `'1'` in the Tauri shell's build (`--mode shell`, `.env.shell`); unset in the Hub's build. */
  readonly VITE_HNG_SHELL?: string;
}
/** The release the app was built from (the repository's VERSION file), set by vite.config.ts. */
declare const __APP_VERSION__: string;

/** A hash of the remote screen renderer files in public/assets, set by vite.config.ts. */
declare const __REMOTE_RENDERER_VERSION__: string;
