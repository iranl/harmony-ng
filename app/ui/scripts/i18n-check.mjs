#!/usr/bin/env node
/**
 * Check the translation catalogues against English (the reference).
 *
 * Fails when a catalogue misses a key, has a key English does not have, uses different
 * `{placeholders}` than English, or when `machine-translated.json` names a key that does not exist.
 * The catalogues are TypeScript modules: they are transpiled in memory with the project's own
 * TypeScript, then evaluated, so no build or extra dependency is needed.
 *
 * Usage: node scripts/i18n-check.mjs [root-directory]
 */
import { existsSync } from 'node:fs';
import { readFile } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import ts from 'typescript';

const LOCALES = ['en', 'de', 'es', 'fr', 'it', 'nl', 'nb', 'nn', 'he'];
const PLACEHOLDER = /\{([a-zA-Z0-9_]+)\}/g;
const DEFAULT_ROOT = fileURLToPath(new URL('..', import.meta.url));

function isPluralMessage(value) {
  return (
    typeof value === 'object' &&
    value !== null &&
    typeof value.other === 'string' &&
    Object.values(value).every((form) => typeof form === 'string')
  );
}

async function loadCatalog(file) {
  const source = await readFile(file, 'utf8');
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
    fileName: file,
  });
  const url = `data:text/javascript;base64,${Buffer.from(outputText, 'utf8').toString('base64')}`;
  const module = await import(url);
  const catalog = module.default;
  if (typeof catalog !== 'object' || catalog === null) {
    throw new Error(`${file} does not export a catalogue object by default`);
  }
  return catalog;
}

function flattenCatalog(node, prefix, keys) {
  for (const [key, value] of Object.entries(node)) {
    const path = prefix ? `${prefix}.${key}` : key;
    if (typeof value === 'string' || isPluralMessage(value)) {
      keys.set(path, value);
    } else if (typeof value === 'object' && value !== null) {
      flattenCatalog(value, path, keys);
    }
  }
  return keys;
}

function placeholders(text) {
  return [...text.matchAll(PLACEHOLDER)].map((match) => match[1]).sort();
}

function samePlaceholders(reference, translated) {
  if (reference.length !== translated.length) return false;
  return reference.every((name, index) => name === translated[index]);
}

function formatList(values) {
  return values.length === 0 ? 'none' : values.map((value) => `"${value}"`).join(', ');
}

function checkMessage(locale, key, reference, translated, problems) {
  if (typeof reference === 'string') {
    if (typeof translated !== 'string') {
      problems.push(`${locale}: "${key}" must be a text, not a plural message.`);
      return;
    }
    const expected = placeholders(reference);
    const actual = placeholders(translated);
    if (!samePlaceholders(expected, actual)) {
      problems.push(
        `${locale}: "${key}" has placeholders {${actual.join(', ')}} but English has {${expected.join(', ')}}.`,
      );
    }
    return;
  }

  if (typeof translated !== 'object' || translated === null) {
    problems.push(`${locale}: "${key}" must be a plural message.`);
    return;
  }

  for (const [category, form] of Object.entries(reference)) {
    if (typeof translated[category] !== 'string') {
      problems.push(`${locale}: "${key}" misses the plural form "${category}".`);
      continue;
    }
    const expected = placeholders(form);
    const actual = placeholders(translated[category]);
    if (!samePlaceholders(expected, actual)) {
      problems.push(
        `${locale}: "${key}.${category}" has placeholders {${actual.join(', ')}} but English has {${expected.join(', ')}}.`,
      );
    }
  }

  // A language may add categories (for example Spanish "many"); their placeholders still have to
  // match the English "other" form, which is what the UI falls back to.
  for (const category of Object.keys(translated)) {
    if (category in reference) continue;
    const expected = placeholders(reference.other);
    const actual = placeholders(translated[category]);
    if (!samePlaceholders(expected, actual)) {
      problems.push(
        `${locale}: "${key}.${category}" has placeholders {${actual.join(', ')}} but English "other" has {${expected.join(', ')}}.`,
      );
    }
  }
}

async function checkMachineTranslations(root, locales, problems) {
  const file = join(root, 'src/lib/i18n/machine-translated.json');
  if (!existsSync(file)) return new Map();

  const data = JSON.parse(await readFile(file, 'utf8'));
  const counts = new Map();
  for (const [code, keys] of Object.entries(data)) {
    if (code === 'about') {
      if (typeof keys !== 'string')
        problems.push('machine-translated.json: "about" must be a text.');
      continue;
    }
    if (!LOCALES.includes(code)) {
      problems.push(`machine-translated.json lists an unknown language "${code}".`);
      continue;
    }
    if (!Array.isArray(keys)) {
      problems.push(`machine-translated.json: "${code}" must be a list of keys.`);
      continue;
    }
    const catalog = locales.get(code);
    // A missing catalogue is already reported; its list cannot be checked against it.
    if (!catalog) continue;
    for (const key of keys) {
      if (!catalog.has(key)) {
        problems.push(`machine-translated.json: "${key}" does not exist in ${code}.`);
      }
    }
    counts.set(code, keys.length);
  }
  return counts;
}

async function main() {
  const root = process.argv[2] ? resolve(process.argv[2]) : DEFAULT_ROOT;
  const problems = [];
  const locales = new Map();

  for (const code of LOCALES) {
    const file = join(root, 'src/lib/i18n/locales', `${code}.ts`);
    if (!existsSync(file)) {
      problems.push(`missing catalogue ${file}`);
      continue;
    }
    locales.set(code, flattenCatalog(await loadCatalog(file), '', new Map()));
  }

  const reference = locales.get('en');
  if (reference) {
    for (const code of LOCALES) {
      if (code === 'en' || !locales.has(code)) continue;
      const catalog = locales.get(code);
      const missing = [...reference.keys()].filter((key) => !catalog.has(key));
      const extra = [...catalog.keys()].filter((key) => !reference.has(key));
      if (missing.length > 0) problems.push(`${code}: missing keys ${formatList(missing)}.`);
      if (extra.length > 0)
        problems.push(`${code}: keys English does not have ${formatList(extra)}.`);
      for (const [key, translated] of catalog) {
        const english = reference.get(key);
        if (english !== undefined) checkMessage(code, key, english, translated, problems);
      }
    }
  }

  const machineCounts = await checkMachineTranslations(root, locales, problems);

  if (problems.length > 0) {
    console.error(`i18n: ${problems.length} problem(s)`);
    for (const problem of problems) console.error(`  - ${problem}`);
    process.exitCode = 1;
    return;
  }

  console.log(`i18n: ${LOCALES.length} languages, ${reference?.size ?? 0} keys each.`);
  if (machineCounts.size > 0) {
    const summary = LOCALES.filter((code) => machineCounts.has(code))
      .map((code) => `${code} ${machineCounts.get(code)}`)
      .join(', ');
    console.log(`machine translations still to check: ${summary}.`);
  }
  console.log('i18n: OK');
}

main().catch((error) => {
  console.error(`i18n: ${error instanceof Error ? error.message : String(error)}`);
  process.exitCode = 1;
});
