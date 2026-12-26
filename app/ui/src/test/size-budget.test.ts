/// <reference types="node" />
import { execFileSync } from 'node:child_process';
import { cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { expect, it, onTestFinished } from 'vitest';

it('counts the chunks a language imports from its folder and from another one', () => {
  const root = mkdtempSync(join(tmpdir(), 'size-budget-'));
  onTestFinished(() => rmSync(root, { recursive: true, force: true }));
  const files = {
    'src/lib/i18n/locales/en.ts': '',
    'dist/index.html': '<!doctype html>',
    'dist/assets/en-abc.js': 'import"./near.js";import{a}from"../shared/far.js";',
    'dist/assets/near.js': 'near()',
    'dist/shared/far.js': 'export const a=1',
  };
  for (const [file, content] of Object.entries(files)) {
    mkdirSync(dirname(join(root, file)), { recursive: true });
    writeFileSync(join(root, file), content);
  }
  // The script measures the dist/ next to its own folder
  const script = join(root, 'scripts/size-budget.mjs');
  cpSync(resolve(process.cwd(), 'scripts/size-budget.mjs'), script);
  const json = join(root, 'size.json');
  execFileSync(process.execPath, [script, '--json', json]);

  const sizes = JSON.parse(readFileSync(json, 'utf8'));
  expect(sizes.files).toBe(4);
  expect(sizes.first_load).toBe(sizes.whole_app);
});
