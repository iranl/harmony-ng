import { describe, expect, it } from 'vitest';
import { accountNameProblem, passwordProblem, tokenNameProblem } from './credentials';

describe('the limits the Hub puts on names and passwords (docs/API.md 11.1, 11.3)', () => {
  it('takes an account name under 64 bytes of letters, digits and . _ @ + -', () => {
    expect(accountNameProblem('bob')).toBeNull();
    expect(accountNameProblem(' ')).toBe('users.name_required');
    expect(accountNameProblem('user+home@example.com')).toBeNull();
    expect(accountNameProblem('x'.repeat(63))).toBeNull();
    expect(accountNameProblem('x'.repeat(64))).toBe('users.name_too_long');
    expect(accountNameProblem('a:b')).toBe('users.name_invalid');
    expect(accountNameProblem('a b')).toBe('users.name_invalid');
    expect(accountNameProblem('bob ')).toBeNull();
    expect(accountNameProblem('é')).toBe('users.name_invalid');
    expect(accountNameProblem('a\nb')).toBe('users.name_invalid');
  });

  it('takes a password of at most 128 bytes, required only where one is needed', () => {
    expect(passwordProblem('', false)).toBeNull();
    expect(passwordProblem('', true)).toBe('users.password_required');
    expect(passwordProblem('x'.repeat(128), true)).toBeNull();
    expect(passwordProblem('x'.repeat(129), true)).toBe('users.password_too_long');
  });

  it('takes a token name of at most 63 bytes', () => {
    expect(tokenNameProblem('Home Assistant')).toBeNull();
    expect(tokenNameProblem('')).toBe('tokens.name_required');
    expect(tokenNameProblem('x'.repeat(64))).toBe('tokens.name_too_long');
  });
});
