#!/usr/bin/env node
// Gzips every file in dist/ and checks two budgets (docs/UI_DESIGN.md section 16):
// - the first load: index.html, what it loads (scripts, preloads, stylesheets) and the largest
//   translation, the most a browser fetches before the Remote tab works;
// - the whole app, every file the Hub's update package carries: the app is stored gzipped on the
//   Hub's flash (/cache/www/app, build/build_webui.py), so this sum is the room it takes there.
//   RAM: while the Hub serves the app, hub_daemon's static cache bounds it (at most 256 KB on a
//   32 MB Hub, the rest streamed from flash, http_server.c). An online update holds the package,
//   the app included, in /tmp (update.sh), where each file takes whole 4 KB pages: about 1 MB for
//   the 186 files of main, so there the number of files counts more than this sum.
import { readdir, readFile } from 'node:fs/promises';
import { basename, join, relative, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { gzipSync } from 'node:zlib';

const FIRST_LOAD_BUDGET_BYTES = 250 * 1024;
const WHOLE_APP_BUDGET_BYTES = 700 * 1024;
const DIST_DIR = fileURLToPath(new URL('../dist/', import.meta.url));
const LOCALES_DIR = fileURLToPath(new URL('../src/lib/i18n/locales/', import.meta.url));

async function collectFiles(directory) {
  const entries = await readdir(directory, { withFileTypes: true });
  const files = [];

  for (const entry of entries) {
    const path = join(directory, entry.name);
    if (entry.isDirectory()) {
      files.push(...(await collectFiles(path)));
    } else if (entry.isFile()) {
      files.push(path);
    }
  }

  return files;
}

function kibibytes(bytes) {
  return (bytes / 1024).toFixed(1);
}

/** The dist/ files index.html loads itself: its scripts, module preloads and stylesheets. */
async function firstLoadFiles() {
  const html = await readFile(join(DIST_DIR, 'index.html'), 'utf8');
  const references = [...html.matchAll(/\b(?:src|href)="\.?\/?([^"#?]+)"/g)].map(
    (match) => match[1],
  );
  return new Set(['index.html', ...references.filter((path) => !/^[a-z]+:/i.test(path))]);
}

/**
 * The translations loaded on demand: Vite names a dynamic import's chunk after its module
 * (`assets/fr-<hash>.js` for `locales/fr.ts`). English is in the first load already.
 */
async function translationFiles(rows) {
  const codes = (await readdir(LOCALES_DIR))
    .filter((name) => name.endsWith('.ts') && name !== 'en.ts')
    .map((name) => name.slice(0, -'.ts'.length));
  return rows.filter((row) =>
    codes.some((code) => new RegExp(`^${code}-[\\w-]+\\.js$`).test(basename(row.file))),
  );
}

function check(name, bytes, budget) {
  const line = `${name}: ${kibibytes(bytes)} KiB of ${kibibytes(budget)} KiB gzipped.`;
  if (bytes > budget) {
    console.error(`Over budget, ${line}`);
    return false;
  }
  console.log(`Within budget, ${line}`);
  return true;
}

async function main() {
  let paths;
  try {
    paths = await collectFiles(DIST_DIR);
  } catch {
    console.error('dist/ not found: run "npm run build" before the size budget check.');
    process.exitCode = 1;
    return;
  }

  if (paths.length === 0) {
    console.error('dist/ is empty: run "npm run build" before the size budget check.');
    process.exitCode = 1;
    return;
  }

  const rows = [];
  for (const path of paths.sort()) {
    const contents = await readFile(path);
    rows.push({
      file: relative(DIST_DIR, path).split(sep).join('/'),
      raw: contents.byteLength,
      gzip: gzipSync(contents, { level: 9 }).byteLength,
    });
  }

  const first = await firstLoadFiles();
  const translations = await translationFiles(rows);
  if (translations.length === 0) {
    // Without them the first load would be measured without a translation: say so, not pass.
    console.error('No translation chunk found in dist/assets: the first load cannot be measured.');
    process.exitCode = 1;
    return;
  }

  const totalRaw = rows.reduce((sum, row) => sum + row.raw, 0);
  const totalGzip = rows.reduce((sum, row) => sum + row.gzip, 0);
  const fileWidth = Math.max('File'.length, ...rows.map((row) => row.file.length));
  const rawWidth = Math.max('Raw'.length, ...rows.map((row) => kibibytes(row.raw).length));
  const gzipWidth = Math.max('Gzip'.length, ...rows.map((row) => kibibytes(row.gzip).length));

  console.log(
    `${'File'.padEnd(fileWidth)}  ${'Raw'.padStart(rawWidth)}  ${'Gzip'.padStart(gzipWidth)}  First load`,
  );
  for (const row of rows) {
    const mark = first.has(row.file) ? 'yes' : translations.includes(row) ? 'one of' : '';
    console.log(
      `${row.file.padEnd(fileWidth)}  ${kibibytes(row.raw).padStart(rawWidth)}  ${kibibytes(row.gzip).padStart(gzipWidth)}  ${mark}`,
    );
  }
  console.log(
    `${'Total'.padEnd(fileWidth)}  ${kibibytes(totalRaw).padStart(rawWidth)}  ${kibibytes(totalGzip).padStart(gzipWidth)}`,
  );

  const firstGzip =
    rows.filter((row) => first.has(row.file)).reduce((sum, row) => sum + row.gzip, 0) +
    Math.max(...translations.map((row) => row.gzip));
  const firstOk = check('first load', firstGzip, FIRST_LOAD_BUDGET_BYTES);
  const wholeOk = check('whole app', totalGzip, WHOLE_APP_BUDGET_BYTES);
  if (!firstOk || !wholeOk) process.exitCode = 1;
}

await main();
