// The preview is dynamically imported, so a normal Vite build cannot catch missing assets.
import { readFileSync } from 'node:fs';
for (const name of ['remote_render.wasm', 'remote_render.js', 'remote_preview.js']) {
  let bytes;
  try {
    bytes = readFileSync(new URL('./public/assets/' + name, import.meta.url));
  } catch {
    throw new Error('Missing ' + name + '. From the repository root, run tools/remote_render/build.sh --wasm android-app/public/assets with Emscripten.');
  }
  if (!bytes.length || (name.endsWith('.wasm') && !WebAssembly.validate(bytes))) {
    throw new Error('Invalid touchscreen preview asset ' + name);
  }
}
