import type { HubHttpClient } from './http';
import type {
  DevBuild,
  DevBuildList,
  HubUpdateStatus,
  UpdateChannelState,
  UpdateCheckResult,
} from './types';

/**
 * The Hub's software update (docs/API.md section 2). The Hub answers every "is there an update"
 * itself (`update_available`, the way back from a development build included) and reads its own
 * update source: the app asks it, and fetches nothing from the internet (docs/UI_DESIGN.md 16).
 */
type UpdateHttp = Pick<HubHttpClient, 'get' | 'post'>;

export function getUpdateStatus(http: UpdateHttp): Promise<HubUpdateStatus> {
  return http.get<HubUpdateStatus>('/api/update-status');
}

/**
 * The token of a private update source goes with the request, never into the settings. The
 * source itself is the stored `update_repo` setting, which the Hub uses when a request names none.
 */
function tokenBody(token: string): { token?: string } {
  return token ? { token } : {};
}

export function checkForUpdate(http: UpdateHttp, token = ''): Promise<UpdateCheckResult> {
  return http.post<UpdateCheckResult>('/api/update-check', tokenBody(token));
}

/** `409` with `status: "busy"` while an update runs already, `"activity_switch"` during a switch. */
export function applyUpdate(http: UpdateHttp, token = ''): Promise<{ update_run?: string }> {
  return http.post<{ update_run?: string }>('/api/update-apply', tokenBody(token));
}

export type ChannelRequest =
  | { channel: 'stable' | 'beta' | 'nightly' }
  | { channel: 'pr'; pr: number }
  | { channel: 'branch'; branch: string };

export function setUpdateChannel(
  http: UpdateHttp,
  request: ChannelRequest,
): Promise<UpdateChannelState> {
  return http.post<UpdateChannelState>('/api/update-channel', request);
}

export function getDevBuilds(http: UpdateHttp): Promise<DevBuildList> {
  return http.get<DevBuildList>('/api/update-dev-builds');
}

/** The characters the Hub takes in a token (docs/API.md 2.2); it ignores any other token. */
export function isValidToken(token: string): boolean {
  return /^[A-Za-z0-9_-]*$/.test(token);
}

/** A version as the Hub writes it (`v4.1.0 `), without the `v` and the spaces. */
export function plainVersion(version: string | undefined): string {
  return (version ?? '').trim().replace(/^v/, '');
}

function majorOf(version: string): number {
  return Number.parseInt(version.split('.')[0] ?? '', 10);
}

/** A version with a fourth field is a development build (docs/API.md 2.4). */
export function isDevVersion(version: string | undefined): boolean {
  return /^\d+\.\d+\.\d+\.\d+/.test(plainVersion(version));
}

/** The project's release page of a version; built here because `release.json` is not signed. */
export function releasePageUrl(version: string): string | null {
  return /^\d+(\.\d+){2}$/.test(version)
    ? `https://github.com/Harmony-NG/harmony-ng/releases/tag/v${version}`
    : null;
}

/**
 * What the Hub offers, from its update status:
 * - `repair`: an update did not write the Linux 6.18 kernel; the same version installs again
 *   (`incomplete`: the kernel partition holds no bootable kernel);
 * - `update`: a newer version, or the way back from a development build; `releaseUrl` when it
 *   installs with the release bundle only (another major version, or a release not published
 *   for an online update); `rolledBack` when the Hub went back from that version by itself;
 * - `nextMajor`: nothing on this major version, the next one installs with the release bundle.
 */
export type UpdateOffer =
  | { kind: 'repair'; version: string; incomplete: boolean }
  | { kind: 'update'; version: string; releaseUrl: string | null; rolledBack?: true }
  | { kind: 'nextMajor'; version: string; releaseUrl: string | null };

export function updateOffer(status: HubUpdateStatus | null): UpdateOffer | null {
  if (!status || status.updating) return null;
  const current = plainVersion(status.current_version);
  const remote = plainVersion(status.remote_version);
  if (status.kernel_incomplete) return { kind: 'repair', version: current, incomplete: true };
  if (status.update_available && remote) {
    if (remote === current) return { kind: 'repair', version: current, incomplete: false };
    const bundleOnly =
      status.ota_installable === false ||
      (!isDevVersion(remote) && Boolean(current) && majorOf(remote) !== majorOf(current));
    return {
      kind: 'update',
      version: remote,
      releaseUrl: bundleOnly ? releasePageUrl(remote) : null,
      ...(remote === plainVersion(status.update_rolled_back?.version) && { rolledBack: true }),
    };
  }
  const next = plainVersion(status.next_major_version);
  if (next && current && majorOf(next) > majorOf(current)) {
    return { kind: 'nextMajor', version: next, releaseUrl: releasePageUrl(next) };
  }
  return null;
}

/** The Hub went back from this version: it can be tried again, but it is no news. */
export function isRolledBack(offer: UpdateOffer | null): boolean {
  return offer?.kind === 'update' && offer.rolledBack === true;
}

/** An offer the user may hide until a newer version comes; a repair is never hidden. */
export function isDismissible(offer: UpdateOffer): boolean {
  return offer.kind !== 'repair';
}

/**
 * A development build installed on the stable or beta channel with nothing offered: the way back
 * needs a release not older than the build's base, which the channel does not have yet. Returns
 * that base, else null.
 */
export function noWayBackBase(status: HubUpdateStatus | null): string | null {
  if (!status || status.update_available) return null;
  if (status.channel !== 'stable' && status.channel !== 'beta') return null;
  const current = plainVersion(status.current_version);
  return isDevVersion(current) ? current.split('.').slice(0, 3).join('.') : null;
}

/** The channel as the page offers it: pull request and branch builds share "dev" (the picker). */
export type ChannelChoice = 'stable' | 'beta' | 'nightly' | 'dev';

export function channelChoice(status: HubUpdateStatus | null): ChannelChoice {
  switch (status?.channel) {
    case 'beta':
    case 'nightly':
      return status.channel;
    case 'pr':
    case 'branch':
      return 'dev';
    default:
      return 'stable';
  }
}

/** The request for a channel value (`stable`, `pr:317`, `branch:fix-x`), null for a bad one. */
export function channelRequest(value: string): ChannelRequest | null {
  if (value === 'stable' || value === 'beta' || value === 'nightly') return { channel: value };
  const pr = /^pr:([1-9][0-9]{0,5})$/.exec(value);
  if (pr) return { channel: 'pr', pr: Number(pr[1]) };
  const branch = /^branch:([A-Za-z0-9][A-Za-z0-9._-]{0,63})$/.exec(value);
  if (branch && !branch[1].includes('..')) return { channel: 'branch', branch: branch[1] };
  return null;
}

/** The pull request and branch builds the picker offers: nightly has a channel of its own. */
export function pickableDevBuilds(builds: readonly DevBuild[]): DevBuild[] {
  return builds.filter(
    (build) => (build.kind === 'pr' || build.kind === 'branch') && channelRequest(build.channel),
  );
}
