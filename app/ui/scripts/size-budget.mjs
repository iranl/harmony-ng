#!/usr/bin/env node
// Gzips every file in dist/ and checks two budgets (docs/UI_DESIGN.md section 16):
// - the first load: index.html, what it loads (scripts, preloads, stylesheets) and the largest
//   language, the most a browser fetches before the Remote tab works;
// - the whole app, every file the Hub's update package carries: the app is stored gzipped on the
//   Hub's flash (/cache/www/app, build/build_webui.py), so this sum is the room it takes there.
//   RAM: while the Hub serves the app, hub_daemon's static cache bounds it (at most 256 KB on a
//   32 MB Hub, the rest streamed from flash, http_server.c). An online update holds the package,
//   the app included, in /tmp (update.sh), where each file takes whole 4 KB pages: about 1 MB for
//   the 186 files of main, so there the number of files counts more than this sum.
// With `--json <file>`, writes the sizes to that file instead of checking the budgets: each
// firmware release records them (scripts/app_size.py).
import { readdir, readFile, writeFile } from 'node:fs/promises';
import { basename, join, posix, relative, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { gzipSync } from 'node:zlib';

const FIRST_LOAD_BUDGET_BYTES = 250 * 1024;
const WHOLE_APP_BUDGET_BYTES = 800 * 1024;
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

/** `file` of dist/ and the chunks it imports statically, theirs included. */
async function withImports(file, found = new Set()) {
  if (found.has(file)) return found;
  found.add(file);
  const code = await readFile(join(DIST_DIR, file), 'utf8');
  for (const [, chunk] of code.matchAll(/\b(?:from|import)\s*["'`](\.\.?\/[^"'`]+\.js)["'`]/g)) {
    await withImports(posix.join(posix.dirname(file), chunk), found);
  }
  return found;
}

/**
 * The languages, of which a visit loads one: Vite names a dynamic import's chunk after its module
 * (`assets/fr-<hash>.js` for `locales/fr.ts`).
 */
async function languageFiles(rows) {
  const codes = (await readdir(LOCALES_DIR))
    .filter((name) => name.endsWith('.ts'))
    .map((name) => name.slice(0, -'.ts'.length));
  return codes.map((code) => {
    const row = rows.find(({ file }) => new RegExp(`^${code}-[\\w-]+\\.js$`).test(basename(file)));
    if (!row) throw new Error(`No chunk of the language "${code}" found in dist/assets.`);
    return row.file;
  });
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
  const { json } = parseArgs({ options: { json: { type: 'string' } } }).values;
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
  const languages = await languageFiles(rows);

  const totalRaw = rows.reduce((sum, row) => sum + row.raw, 0);
  const totalGzip = rows.reduce((sum, row) => sum + row.gzip, 0);
  const fileWidth = Math.max('File'.length, ...rows.map((row) => row.file.length));
  const rawWidth = Math.max('Raw'.length, ...rows.map((row) => kibibytes(row.raw).length));
  const gzipWidth = Math.max('Gzip'.length, ...rows.map((row) => kibibytes(row.gzip).length));

  console.log(
    `${'File'.padEnd(fileWidth)}  ${'Raw'.padStart(rawWidth)}  ${'Gzip'.padStart(gzipWidth)}  First load`,
  );
  for (const row of rows) {
    const mark = first.has(row.file) ? 'yes' : languages.includes(row.file) ? 'one of' : '';
    console.log(
      `${row.file.padEnd(fileWidth)}  ${kibibytes(row.raw).padStart(rawWidth)}  ${kibibytes(row.gzip).padStart(gzipWidth)}  ${mark}`,
    );
  }
  console.log(
    `${'Total'.padEnd(fileWidth)}  ${kibibytes(totalRaw).padStart(rawWidth)}  ${kibibytes(totalGzip).padStart(gzipWidth)}`,
  );

  // Each language with the chunks only it needs: what the page loads already counts once.
  const gzipOf = (files) =>
    rows.filter((row) => files.has(row.file)).reduce((sum, row) => sum + row.gzip, 0);
  const firstLoads = await Promise.all(
    languages.map(async (file) => gzipOf(new Set([...first, ...(await withImports(file))]))),
  );
  const firstGzip = Math.max(...firstLoads);

  if (json !== undefined) {
    const sizes = { first_load: firstGzip, whole_app: totalGzip, files: rows.length };
    await writeFile(json, `${JSON.stringify(sizes)}\n`);
    return;
  }

  const firstOk = check('first load', firstGzip, FIRST_LOAD_BUDGET_BYTES);
  const wholeOk = check('whole app', totalGzip, WHOLE_APP_BUDGET_BYTES);
  if (!firstOk || !wholeOk) process.exitCode = 1;
}

await main();
