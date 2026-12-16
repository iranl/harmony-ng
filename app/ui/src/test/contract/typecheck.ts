import ts from 'typescript';
import { isRecord } from '../../lib/util/guards';
import { keyedById, memberPath } from './shape';

/**
 * Checks real Hub answers against the TypeScript types the app gives them, with the compiler
 * itself: each answer becomes `const a0 = <answer> satisfies <type>` in a source file that only
 * exists in memory, next to this module so the type expressions import the app's own modules.
 * Nothing is written to disk.
 */

export interface TypedAnswer {
  value: unknown;
  /** A type expression, resolved from this directory: `import('../../lib/services/types').X`. */
  type: string;
}

export interface TypeProblem {
  /** Path of the value the compiler points at, as `shape.ts` writes it: `devices[].icon`. */
  path: string;
  /**
   * `extra`: a member the type does not declare, which the app ignores. The compiler names at
   * most one per object, and none in an object that also has a type problem: the comparison with
   * the fixture lists them all. `type`: anything else, where the app may read the wrong thing.
   */
  kind: 'extra' | 'type';
  message: string;
}

/** TS2353 and TS2561: an object literal names a member its type does not have. */
const EXCESS_PROPERTY_CODES = new Set([2353, 2561]);
const MAX_MESSAGE = 240;
// On Windows the URL's path is /C:/..., which the compiler does not find: without the first slash.
const DIRECTORY = decodeURIComponent(new URL('.', import.meta.url).pathname).replace(
  /^\/(?=[A-Za-z]:\/)/,
  '',
);
const FILE_NAME = `${DIRECTORY}__hub_answers__.ts`;

const COMPILER_OPTIONS: ts.CompilerOptions = {
  strict: true,
  noEmit: true,
  skipLibCheck: true,
  target: ts.ScriptTarget.ES2023,
  module: ts.ModuleKind.ESNext,
  moduleResolution: ts.ModuleResolutionKind.Bundler,
  lib: ['lib.es2023.d.ts', 'lib.dom.d.ts'],
  types: [],
};

/** The source text, and for each of its lines the answer and the JSON path written there. */
interface AnswerSource {
  text: string;
  lines: { answer: number; path: string }[];
}

/** Writes `value` as a literal, one member or element per line. */
function writeLiteral(
  source: AnswerSource,
  answer: number,
  value: unknown,
  path: string,
  depth: number,
  head: string,
  tail: string,
): void {
  const line = (text: string) => {
    source.text += `${'  '.repeat(depth)}${text}\n`;
    source.lines.push({ answer, path });
  };
  if (Array.isArray(value) && value.length > 0) {
    line(`${head}[`);
    value.forEach((item) =>
      writeLiteral(source, answer, item, memberPath(path, '[]'), depth + 1, '', ','),
    );
    line(`]${tail}`);
  } else if (isRecord(value) && Object.keys(value).length > 0) {
    line(`${head}{`);
    const byId = keyedById(value);
    for (const [key, item] of Object.entries(value)) {
      const where = memberPath(path, byId ? '<id>' : key);
      writeLiteral(source, answer, item, where, depth + 1, `${JSON.stringify(key)}: `, ',');
    }
    line(`}${tail}`);
  } else {
    line(`${head}${JSON.stringify(value) ?? 'undefined'}${tail}`);
  }
}

function answerSource(answers: readonly TypedAnswer[]): AnswerSource {
  const source: AnswerSource = { text: '', lines: [] };
  answers.forEach(({ value, type }, index) =>
    writeLiteral(source, index, value, '', 0, `export const a${index} = `, ` satisfies ${type};`),
  );
  return source;
}

/**
 * The innermost message of a chain, the compiler's most precise words for the problem, with the
 * long object types it quotes (the whole answer, often) shortened to `{...}`.
 */
function innermost(message: string | ts.DiagnosticMessageChain): string {
  let chain = message;
  while (typeof chain !== 'string' && chain.next?.length) chain = chain.next[0];
  const text = (typeof chain === 'string' ? chain : chain.messageText).replace(
    /'\{[^']{40,}\}(\[\])?'/g,
    "'{...}$1'",
  );
  return text.length > MAX_MESSAGE ? `${text.slice(0, MAX_MESSAGE)}...` : text;
}

/** The problems of each answer, in the order given; an empty list for an answer that fits. */
export function checkTypes(answers: readonly TypedAnswer[]): TypeProblem[][] {
  const source = answerSource(answers);
  const file = ts.createSourceFile(FILE_NAME, source.text, ts.ScriptTarget.ES2023, true);
  const host = ts.createCompilerHost(COMPILER_OPTIONS);
  const { getSourceFile, fileExists, readFile } = host;
  host.getSourceFile = (name, ...rest) =>
    name === FILE_NAME ? file : getSourceFile.call(host, name, ...rest);
  host.fileExists = (name) => name === FILE_NAME || fileExists.call(host, name);
  host.readFile = (name) => (name === FILE_NAME ? source.text : readFile.call(host, name));

  const program = ts.createProgram([FILE_NAME], COMPILER_OPTIONS, host);
  // The same problem in every element of an array is reported once.
  const problems = answers.map(() => new Map<string, TypeProblem>());
  for (const diagnostic of program.getSemanticDiagnostics(file)) {
    const line = file.getLineAndCharacterOfPosition(diagnostic.start ?? 0).line;
    const { answer, path } = source.lines[line] ?? { answer: 0, path: '' };
    const kind = EXCESS_PROPERTY_CODES.has(diagnostic.code) ? 'extra' : 'type';
    const message = innermost(diagnostic.messageText);
    problems[answer].set(`${kind} ${path} ${message}`, { path, kind, message });
  }
  return problems.map((found) => [...found.values()]);
}
