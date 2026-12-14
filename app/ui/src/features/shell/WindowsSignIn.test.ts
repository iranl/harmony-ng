import { render, screen } from '@testing-library/svelte';
import userEvent from '@testing-library/user-event';
import { describe, expect, it, vi } from 'vitest';
import { WindowsAccounts } from '../../lib/platform/windows-accounts';
import SignInCard from './SignInCard.svelte';
describe('Desktop Hub sign-in card', () => {
  it('leaves manual entry available after cancellation and ignores a picker reply after a Hub change', async () => {
    const user = userEvent.setup();
    const signIn = vi.fn();
    let finish: (v: [string, string] | null) => void = () => {};
    const pickPassword = () =>
      new Promise<[string, string] | null>((done) => {
        finish = done;
      });
    const card = render(SignInCard, { props: { signIn, pickPassword, hubName: 'First Hub' } });
    const picker = screen.getByRole('button', { name: 'AutoFill with Passwords' });
    await user.click(picker);
    finish(null);
    const input = screen.getByLabelText('Password');
    await user.type(input, 'test entry');
    expect(input).toHaveValue('test entry');
    await user.clear(input);
    await user.click(picker);
    await card.rerender({ signIn, pickPassword, hubName: 'Second Hub' });
    finish(['other', 'fixture']);
    await user.tab();
    expect(input).toHaveValue('');
    expect(screen.getByLabelText('User name')).toHaveValue('admin');
    expect(signIn).not.toHaveBeenCalled();
  });
  it('keeps unverified addresses out of Bitwarden and ignores a stale Hub form', async () => {
    const user = userEvent.setup();
    const signIn = vi.fn();
    const windows = new WindowsAccounts(async () => {
      throw new Error('unexpected call');
    });
    windows.selected = {
      epoch: 4,
      origin: 'http://192.168.1.86:8089',
      name: 'First Hub',
      autoFill: 'https://harmony-ng.downwithmusk.ca/',
      hubUri: null,
      warning: 'Unencrypted HTTP',
      canRemember: false,
      saved: [],
    };
    render(SignInCard, { props: { windows, signIn } });
    await user.click(screen.getByRole('button', { name: 'Password manager help' }));
    expect(screen.queryByRole('button', { name: 'Copy Hub URL' })).toBeNull();
    expect(screen.getByText(/No verified local hostname/)).toBeVisible();
    const input = screen.getByLabelText('Password');
    await user.type(input, 'sample entry');
    windows.selected = { ...windows.selected, epoch: 5, name: 'Second Hub' };
    await user.click(screen.getByRole('button', { name: 'Sign in once' }));
    expect(input).toHaveValue('');
    expect(signIn).not.toHaveBeenCalled();
  });
  it.each(['once', 'remember'])(
    'requires an explicit %s action after assisted paste',
    async (mode) => {
      const user = userEvent.setup();
      const signIn = vi.fn().mockResolvedValue(undefined);
      const windows = new WindowsAccounts(async () => {
        throw new Error('unexpected call');
      });
      windows.selected = {
        epoch: 1,
        origin: 'http://192.168.1.86:8089',
        name: 'Test Hub',
        canRemember: true,
        hubUri: 'http://harmony-ng-unit-1.local:8089',
        autoFill: 'https://harmony-ng.downwithmusk.ca/',
        warning: 'Unencrypted HTTP',
        saved: [],
      };
      render(SignInCard, { props: { windows, signIn } });
      expect(screen.getByText(/Test Hub/)).toHaveTextContent('192.168.1.86:8089');
      const name = screen.getByLabelText('User name');
      expect(name).toHaveValue('admin');
      await user.clear(name);
      await user.type(name, 'operator');
      const password = screen.getByLabelText('Password');
      expect(password).toHaveAttribute('type', 'password');
      await user.click(password);
      await user.paste('sample entry');
      await user.keyboard('{Enter}');
      await user.click(screen.getByRole('button', { name: /show password/i }));
      expect(password).toHaveAttribute('type', 'text');
      expect(signIn).not.toHaveBeenCalled();
      await user.click(screen.getByRole('button', { name: 'Password manager help' }));
      await user.click(screen.getByRole('button', { name: 'Copy AutoFill URL' }));
      expect(await navigator.clipboard.readText()).toBe('https://harmony-ng.downwithmusk.ca/');
      expect(screen.queryByText(/harmony-ng-unit-1/)).toBeNull();
      await user.click(screen.getByRole('button', { name: 'Copy Hub URL' }));
      expect(await navigator.clipboard.readText()).toBe('http://harmony-ng-unit-1.local:8089');
      expect(signIn).not.toHaveBeenCalled();
      await user.click(
        screen.getByRole('button', {
          name: mode === 'remember' ? 'Sign in and remember' : 'Sign in once',
        }),
      );
      expect(signIn).toHaveBeenCalledWith('operator', 'sample entry', mode);
      expect(screen.getByLabelText('Password')).toHaveValue('');
      expect(screen.getByLabelText('Password')).toHaveAttribute('type', 'password');
    },
  );
});
