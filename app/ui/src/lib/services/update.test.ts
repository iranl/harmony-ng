import { describe, expect, it } from 'vitest';
import type { DevBuild, HubUpdateStatus } from './types';
import {
  applyUpdate,
  channelChoice,
  channelRequest,
  checkForUpdate,
  getDevBuilds,
  isDevVersion,
  isDismissible,
  isValidToken,
  noWayBackBase,
  pickableDevBuilds,
  releasePageUrl,
  setUpdateChannel,
  updateOffer,
} from './update';
import { mockHubHttp } from '../../test/mock-hub-http';

const idle: HubUpdateStatus = {
  current_version: '4.0.0',
  remote_version: 'v4.0.0',
  update_available: false,
  ota_installable: true,
  next_major_version: '',
  channel: 'stable',
  updating: false,
  update_state: 'idle',
};

function fakeHttp() {
  return mockHubHttp(
    async () => ({}),
    async () => ({}),
  );
}

describe('update requests', () => {
  it('sends the token of a private source only when there is one, and never a source', async () => {
    const http = fakeHttp();
    await checkForUpdate(http);
    await checkForUpdate(http, 'ghp_abc');
    await applyUpdate(http);
    await applyUpdate(http, 'ghp_abc');
    expect(http.post.mock.calls).toEqual([
      ['/api/update-check', {}],
      ['/api/update-check', { token: 'ghp_abc' }],
      ['/api/update-apply', {}],
      ['/api/update-apply', { token: 'ghp_abc' }],
    ]);
  });

  it('changes the channel and lists the development builds', async () => {
    const http = fakeHttp();
    await setUpdateChannel(http, { channel: 'pr', pr: 317 });
    await getDevBuilds(http);
    expect(http.post).toHaveBeenCalledWith('/api/update-channel', { channel: 'pr', pr: 317 });
    expect(http.get).toHaveBeenCalledWith('/api/update-dev-builds');
  });
});

describe('updateOffer', () => {
  it('offers nothing while up to date, while unknown or while an update runs', () => {
    expect(updateOffer(null)).toBeNull();
    expect(updateOffer(idle)).toBeNull();
    expect(
      updateOffer({ ...idle, update_available: true, remote_version: 'v4.1.0', updating: true }),
    ).toBeNull();
  });

  it('offers a newer version of the same major to install online', () => {
    expect(updateOffer({ ...idle, update_available: true, remote_version: 'v4.1.0' })).toEqual({
      kind: 'update',
      version: '4.1.0',
      releaseUrl: null,
    });
  });

  it('offers an update online when the Hub does not say which version it runs', () => {
    expect(
      updateOffer({
        ...idle,
        current_version: '',
        update_available: true,
        remote_version: '4.1.0',
      }),
    ).toEqual({ kind: 'update', version: '4.1.0', releaseUrl: null });
  });

  it('sends a release published for the bundle only, or another major, to its release page', () => {
    expect(
      updateOffer({
        ...idle,
        update_available: true,
        remote_version: 'v4.1.0',
        ota_installable: false,
      }),
    ).toEqual({
      kind: 'update',
      version: '4.1.0',
      releaseUrl: 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.1.0',
    });
    expect(
      updateOffer({
        ...idle,
        current_version: '3.1.2',
        update_available: true,
        remote_version: '4.0.0',
      }),
    ).toMatchObject({ kind: 'update', releaseUrl: expect.stringContaining('/v4.0.0') });
  });

  it('offers the way back from a development build, a lower version, online', () => {
    expect(
      updateOffer({
        ...idle,
        current_version: '4.0.0.24',
        remote_version: '4.0.0',
        update_available: true,
      }),
    ).toEqual({ kind: 'update', version: '4.0.0', releaseUrl: null });
  });

  it('names the next major version when this one has nothing newer', () => {
    expect(
      updateOffer({ ...idle, current_version: '3.1.2', next_major_version: 'v4.0.0' }),
    ).toEqual({
      kind: 'nextMajor',
      version: '4.0.0',
      releaseUrl: 'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.0.0',
    });
    expect(updateOffer({ ...idle, next_major_version: '4.0.0' })).toBeNull();
  });

  it('asks to install again after a failed kernel write', () => {
    expect(updateOffer({ ...idle, update_available: true, remote_version: 'v4.0.0' })).toEqual({
      kind: 'repair',
      version: '4.0.0',
      incomplete: false,
    });
    expect(updateOffer({ ...idle, kernel_incomplete: true })).toEqual({
      kind: 'repair',
      version: '4.0.0',
      incomplete: true,
    });
  });

  it('lets the user hide a version, never a repair', () => {
    expect(isDismissible({ kind: 'update', version: '4.1.0', releaseUrl: null })).toBe(true);
    expect(isDismissible({ kind: 'nextMajor', version: '5.0.0', releaseUrl: null })).toBe(true);
    expect(isDismissible({ kind: 'repair', version: '4.0.0', incomplete: false })).toBe(false);
  });
});

describe('channels and development builds', () => {
  it('tells a development build by its fourth version field', () => {
    expect(isDevVersion('4.0.0.24')).toBe(true);
    expect(isDevVersion('v4.0.0')).toBe(false);
    expect(isDevVersion(undefined)).toBe(false);
  });

  it('names the base a development build on stable waits for', () => {
    expect(noWayBackBase({ ...idle, current_version: '4.0.0.24' })).toBe('4.0.0');
    expect(
      noWayBackBase({ ...idle, current_version: '4.0.0.24', update_available: true }),
    ).toBeNull();
    expect(noWayBackBase({ ...idle, current_version: '4.0.0.24', channel: 'nightly' })).toBeNull();
    expect(noWayBackBase(idle)).toBeNull();
  });

  it('shows pull request and branch channels as the development build choice', () => {
    expect(channelChoice(null)).toBe('stable');
    expect(channelChoice({ channel: 'beta' })).toBe('beta');
    expect(channelChoice({ channel: 'nightly' })).toBe('nightly');
    expect(channelChoice({ channel: 'pr' })).toBe('dev');
    expect(channelChoice({ channel: 'branch' })).toBe('dev');
  });

  it('builds the channel request of a value, and refuses a bad one', () => {
    expect(channelRequest('beta')).toEqual({ channel: 'beta' });
    expect(channelRequest('pr:317')).toEqual({ channel: 'pr', pr: 317 });
    expect(channelRequest('branch:fix-x.2')).toEqual({ channel: 'branch', branch: 'fix-x.2' });
    for (const bad of ['dev', 'pr:0', 'pr:1234567', 'branch:-x', 'branch:a..b', 'branch:a/b']) {
      expect(channelRequest(bad), bad).toBeNull();
    }
  });

  it('offers only the pull request and branch builds in the picker', () => {
    const build = (kind: DevBuild['kind'], channel: string): DevBuild => ({
      kind,
      channel,
      pr: null,
      folder: null,
      branch: null,
      title: null,
      version: '4.0.0.58',
      sha: null,
      built_at: null,
      size: null,
      installed: false,
      selected: false,
    });
    const builds = [
      build('nightly', 'nightly'),
      build('pr', 'pr:317'),
      build('branch', 'bad value'),
    ];
    expect(pickableDevBuilds(builds).map((b) => b.channel)).toEqual(['pr:317']);
  });

  it('accepts the token characters the Hub takes', () => {
    expect(isValidToken('')).toBe(true);
    expect(isValidToken('ghp_ABC-123')).toBe(true);
    expect(isValidToken('ghp abc')).toBe(false);
    expect(isValidToken('token"')).toBe(false);
  });

  it('builds a release page for a release number only', () => {
    expect(releasePageUrl('4.1.0')).toBe(
      'https://github.com/Harmony-NG/harmony-ng/releases/tag/v4.1.0',
    );
    expect(releasePageUrl('4.1.0.3')).toBeNull();
    expect(releasePageUrl('4.1.0/../x')).toBeNull();
  });
});
