/// <reference types="node" />
import { spawnSync } from 'node:child_process';
import { mkdtempSync, mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { afterEach, describe, expect, it } from 'vitest';

const SCRIPT = resolve(process.cwd(), 'scripts/i18n-check.mjs');
const LOCALES = ['en', 'de', 'es', 'fr', 'it', 'nl', 'nb', 'nn'];
const roots: string[] = [];

function runChecker(root: string) {
  const result = spawnSync(process.execPath, [SCRIPT, root], { encoding: 'utf8' });
  return { status: result.status, stdout: result.stdout, stderr: result.stderr };
}

function writeLocale(root: string, code: string, body: string) {
  writeFileSync(join(root, 'src/lib/i18n/locales', `${code}.ts`), body);
}

/** A minimal but complete set of catalogues; `override` replaces one language's body. */
function makeFixture(override?: { code: string; body: string }) {
  const root = mkdtempSync(join(tmpdir(), 'i18n-check-'));
  roots.push(root);
  mkdirSync(join(root, 'src/lib/i18n/locales'), { recursive: true });

  for (const code of LOCALES) {
    const body =
      override?.code === code
        ? override.body
        : `const catalog = {
  nav: { remote: 'Remote', settings: 'Settings' },
  counts: { items: { one: '{count} item', other: '{count} items' } },
};
export default catalog;`;
    writeLocale(root, code, body);
  }
  return root;
}

afterEach(() => {
  for (const root of roots.splice(0)) rmSync(root, { recursive: true, force: true });
});

describe('i18n checker', () => {
  it('passes on complete catalogues', () => {
    const result = runChecker(makeFixture());

    expect(result.status).toBe(0);
    expect(result.stdout).toContain('8 languages');
    expect(result.stdout).toContain('i18n: OK');
  });

  it('fails on a missing key', () => {
    const root = makeFixture({
      code: 'de',
      body: `const catalog = {
  nav: { remote: 'Fernbedienung' },
  counts: { items: { one: '{count} Ding', other: '{count} Dinge' } },
};
export default catalog;`,
    });
    const result = runChecker(root);

    expect(result.status).toBe(1);
    expect(result.stderr).toContain('de: missing keys "nav.settings"');
  });

  it('fails on a key English does not have', () => {
    const root = makeFixture({
      code: 'fr',
      body: `const catalog = {
  nav: { remote: 'Télécommande', settings: 'Paramètres', extra: 'En trop' },
  counts: { items: { one: '{count} objet', other: '{count} objets' } },
};
export default catalog;`,
    });
    const result = runChecker(root);

    expect(result.status).toBe(1);
    expect(result.stderr).toContain('fr: keys English does not have "nav.extra"');
  });

  it('fails on a placeholder mismatch', () => {
    const root = makeFixture({
      code: 'es',
      body: `const catalog = {
  nav: { remote: 'Mando', settings: 'Ajustes' },
  counts: { items: { one: '{total} elemento', other: '{count} elementos' } },
};
export default catalog;`,
    });
    const result = runChecker(root);

    expect(result.status).toBe(1);
    expect(result.stderr).toContain('es: "counts.items.one" has placeholders {total}');
  });

  it('checks the repository catalogues', () => {
    const result = spawnSync(process.execPath, [SCRIPT], { encoding: 'utf8' });

    expect(result.status).toBe(0);
    expect(result.stdout).toContain('i18n: OK');
  }, 60_000); // it reads every catalogue and source file: seconds on a loaded machine

  function writeMachineList(root: string, lists: Record<string, string[]>) {
    writeFileSync(
      join(root, 'src/lib/i18n/machine-translated.json'),
      JSON.stringify({ about: 'test', ...lists }),
    );
  }

  it('counts the machine translations still to check', () => {
    const root = makeFixture();
    writeMachineList(root, { de: ['nav.remote', 'counts.items'], fr: ['nav.settings'] });

    const result = runChecker(root);

    expect(result.status).toBe(0);
    expect(result.stdout).toMatch(/de 2.*fr 1/);
  });

  it('fails on a listed machine translation that is not a key', () => {
    const root = makeFixture();
    writeMachineList(root, { de: ['nav.nowhere'] });

    const result = runChecker(root);

    expect(result.status).toBe(1);
    expect(result.stdout + result.stderr).toContain('"nav.nowhere" does not exist in de');
  });

  it('reports a missing catalogue even when the machine list names it', () => {
    const root = makeFixture();
    rmSync(join(root, 'src/lib/i18n/locales/nl.ts'));
    writeMachineList(root, { nl: ['nav.remote'] });

    const result = runChecker(root);

    expect(result.status).toBe(1);
    expect(result.stdout + result.stderr).toMatch(/missing catalogue.*nl\.ts/i);
    expect(result.stdout + result.stderr).not.toContain('Cannot read properties');
  });
});
