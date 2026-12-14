import { build } from 'vite';
import { mkdir, readFile, writeFile } from 'node:fs/promises';

const [bundle] = await build({
  configFile: false,
  build: {
    write: false,
    lib: { entry: 'phone/demo.js', formats: ['iife'], name: 'RemoteDemo' },
    rolldownOptions: { output: { codeSplitting: false } },
  },
});
const js = bundle.output.find((file) => file.type === 'chunk').code;
const licenses = await Promise.all(
  ['../LICENSE', 'node_modules/@capacitor/core/LICENSE', 'node_modules/@capacitor/preferences/LICENSE'].map(
    (path) => readFile(path, 'utf8'),
  ),
);
await mkdir('dist', { recursive: true });
await writeFile(
  'dist/phone.html',
  `<!doctype html>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<title>Harmony-NG phone remote demo</title>
<!-- ${licenses.join('\n')} -->
<body><script>${js.replaceAll('</script', '<\\/script')}</script></body>`,
);
