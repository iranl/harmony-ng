// Legacy web UI: every translation key the code asks for exists in all language files (else
// t() shows the English fallback in every language). Runs android-app/scripts/i18n-check.js.
// Runs in Node: no browser, no Hub.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { installFakeDom, makeChecker } from './webui_fake_dom.mjs';

installFakeDom();
const root = fileURLToPath(new URL('..', import.meta.url));
const t = makeChecker('Web UI translation keys');

for (const app of ['android-app']) {
  await t.check(`${app}: every key used in the code is translated`, async () => {
    try {
      execFileSync(process.execPath, [`${root}android-app/scripts/i18n-check.js`, `${root}${app}`], { encoding: 'utf8', stdio: 'pipe' });
    } catch (e) {
      throw new Error((e.stderr || e.stdout || e.message).trim().split('\n').slice(0, 6).join(' | '));
    }
  });
}

t.finish();
