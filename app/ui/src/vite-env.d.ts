/// <reference types="svelte" />
/// <reference types="vite/client" />

/** The release the app was built from (the repository's VERSION file), set by vite.config.ts. */
declare const __APP_VERSION__: string;

/** A hash of the remote screen renderer files in public/assets, set by vite.config.ts. */
declare const __REMOTE_RENDERER_VERSION__: string;
