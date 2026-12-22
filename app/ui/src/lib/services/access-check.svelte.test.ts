import { describe, expect, it } from 'vitest';
import { AccessCheck, checkItems } from './access-check.svelte';
import type { AccessToCheck } from './types';

const toCheck: AccessToCheck = {
  users: [
    { username: 'admin', role: 'admin' },
    { username: 'guest', role: 'admin' },
  ],
  tokens: [
    { id: 'tok_1', name: 'Old script', owner: 'guest', role: 'admin' },
    { id: 'tok_2', name: '', owner: 'ghost', role: 'user', owner_missing: true },
  ],
};

describe('checkItems', () => {
  it('lists accounts then tokens, never the account signed in', () => {
    expect(checkItems(toCheck, 'admin')).toEqual([
      { kind: 'account', id: 'guest', role: 'admin' },
      {
        kind: 'token',
        id: 'tok_1',
        name: 'Old script',
        role: 'admin',
        owner: 'guest',
        ownerGone: false,
      },
      { kind: 'token', id: 'tok_2', name: 'tok_2', role: 'user', owner: 'ghost', ownerGone: true },
    ]);
  });
});

describe('AccessCheck', () => {
  it('keeps a list until its items are dealt with; an account takes its tokens along', () => {
    const check = new AccessCheck();
    check.set(toCheck);

    check.remove({ kind: 'account', id: 'guest', role: 'admin' });
    expect(checkItems(check.list!, 'admin').map((item) => item.id)).toEqual(['tok_2']);

    check.remove({ kind: 'token', id: 'tok_2', name: '', role: 'user', ownerGone: true });
    expect(check.list?.users).toEqual([{ username: 'admin', role: 'admin' }]);

    check.clear();
    expect(check.list).toBeNull();
  });

  it('drops an empty answer, and keeps one that says the tokens could not be read', () => {
    const check = new AccessCheck();

    check.set({ users: [], tokens: [] });
    expect(check.list).toBeNull();

    check.set({ tokens_unreadable: true });
    expect(check.list).toEqual({ tokens_unreadable: true });
  });
});
