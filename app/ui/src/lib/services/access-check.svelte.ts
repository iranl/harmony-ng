/**
 * The accounts and access tokens to check after sign-in was turned on (docs/API.md 11.1,
 * docs/UI_INVENTORY.md 18.05). The switch ends every session, so the list is kept until an admin
 * is signed in again, for as long as the app runs; Users and access shows it then, and can open it
 * again while something is left. Nothing is stored on the Hub: whatever is not deleted keeps
 * working. A restore that turns sign-in on (lot 24) hands its `to_check` here too.
 */
import type { AccessToCheck, UserRole } from './types';

export type CheckItem =
  | { readonly kind: 'account'; readonly id: string; readonly role: UserRole }
  | {
      readonly kind: 'token';
      readonly id: string;
      readonly name: string;
      readonly role: UserRole;
      readonly owner?: string;
      /** The account is gone: the Hub already refuses the token. */
      readonly ownerGone: boolean;
    };

/** The Hub's `to_check` as one list, without the account signed in, which is never offered. */
export function checkItems(toCheck: AccessToCheck, signedIn: string | null): CheckItem[] {
  return [
    ...(toCheck.users ?? [])
      .filter((account) => account.username !== signedIn)
      .map((account): CheckItem => ({ kind: 'account', id: account.username, role: account.role })),
    ...(toCheck.tokens ?? []).map((token): CheckItem => ({
      kind: 'token',
      id: token.id,
      name: token.name || token.id,
      role: token.role,
      owner: token.owner,
      ownerGone: token.owner_missing === true,
    })),
  ];
}

export class AccessCheck {
  /** The last list the Hub gave; null when there is none or everything in it was dealt with. */
  list = $state.raw<AccessToCheck | null>(null);

  /** Keeps a `to_check` answer; one with nothing to show is dropped. */
  set(toCheck: AccessToCheck | undefined): void {
    const hasItems = Boolean(toCheck?.users?.length || toCheck?.tokens?.length);
    this.list = toCheck && (hasItems || toCheck.tokens_unreadable) ? toCheck : null;
  }

  /** An item deleted on the Hub leaves the list, and an account takes its tokens with it. */
  remove(item: CheckItem): void {
    const list = this.list;
    if (!list) return;
    const gone = (kind: CheckItem['kind'], id: string | undefined) =>
      item.kind === kind && item.id === id;
    this.set({
      ...list,
      users: list.users?.filter((account) => !gone('account', account.username)),
      tokens: list.tokens?.filter(
        (token) => !gone('token', token.id) && !gone('account', token.owner),
      ),
    });
  }

  /** Keep all: the list is put away. */
  clear(): void {
    this.list = null;
  }
}

let shared: AccessCheck | null = null;

/** The app's list, created on first use. */
export function appAccessCheck(): AccessCheck {
  shared ??= new AccessCheck();
  return shared;
}
