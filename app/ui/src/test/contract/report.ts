import type { CheckResult } from './check';

/** A read the check fails on: the app cannot read it, or reads it with the wrong type. */
export function breaksTheApp({ failure, types }: CheckResult): boolean {
  return (failure !== undefined && !failure.refused) || types.some((p) => p.kind === 'type');
}

/** The findings as plain text: types and paths, and only the values the compiler quotes. */
export function formatReport(
  results: readonly CheckResult[],
  skipped: readonly { route: string; reason: string }[],
): string {
  const count = (test: (result: CheckResult) => boolean) => results.filter(test).length;
  const lines = [
    `Hub contract check: ${results.length} answers, ${count(breaksTheApp)} breaking, ` +
      `${count((r) => r.failure?.refused === true)} refused by the Hub, ` +
      `${count((r) => Boolean(r.fixture?.length))} different from their fixture`,
    '',
  ];
  for (const result of results) {
    const { name, failure, types, fixture } = result;
    const clean = !failure && types.length === 0 && !fixture?.length;
    const mark = breaksTheApp(result) ? '!!' : clean ? 'OK' : '--';
    lines.push(`${mark}  ${name}${fixture === null && !failure ? '  (no fixture)' : ''}`);
    if (failure) lines.push(`      ${failure.refused ? 'refused' : 'failed'}: ${failure.message}`);
    for (const { kind, path, message } of types)
      lines.push(`      ${kind}  ${path || '.'}: ${message}`);
    for (const { kind, path, fixture: expected, real } of fixture ?? []) {
      lines.push(`      fixture ${kind}  ${path || '.'}: fixture ${expected}, real ${real}`);
    }
  }
  lines.push('', 'Not read:');
  for (const { route, reason } of skipped) lines.push(`      ${route}: ${reason}`);
  return lines.join('\n');
}
