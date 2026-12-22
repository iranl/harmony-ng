// @vitest-environment node
import { describe, expect, it } from 'vitest';
import { checkTypes } from './typecheck';

const types = "import('../../lib/services/types')";

describe('checkTypes', () => {
  it('passes answers that fit their type', () => {
    const answer = { status: 'ok', service: 'hub_daemon', version: '4.0.0' };
    expect(checkTypes([{ value: answer, type: `${types}.HealthResponse` }])).toEqual([[]]);
  });

  it('points at a wrong type, a missing member and a value outside an enum', () => {
    const [wrongType, missing, outside] = checkTypes([
      { value: [{ status: 'ok', service: 1 }], type: `${types}.HealthResponse[]` },
      { value: { status: 'ok' }, type: `${types}.HealthResponse` },
      { value: 'paused', type: `${types}.ActivityStateName` },
    ]);
    expect(wrongType).toEqual([
      {
        path: '[].service',
        kind: 'type',
        message: "Type 'number' is not assignable to type 'string'.",
      },
    ]);
    expect(missing).toEqual([
      expect.objectContaining({
        path: '',
        kind: 'type',
        message: expect.stringContaining("'service'"),
      }),
    ]);
    expect(outside).toEqual([
      expect.objectContaining({ kind: 'type', message: expect.stringContaining('"paused"') }),
    ]);
  });

  it('tells an undeclared member, which the app ignores, from a type problem', () => {
    const answer = { hub: { status: 'ok', service: 'hub_daemon', uptime: 3 } };
    expect(checkTypes([{ value: answer, type: `{ hub: ${types}.HealthResponse }` }])).toEqual([
      [expect.objectContaining({ path: 'hub.uptime', kind: 'extra' })],
    ]);
  });
});
