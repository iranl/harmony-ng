import type { HubHttpClient } from '../../lib/services/http';
import { compareVersions } from '../../lib/services/plugins';
import type { HealthResponse } from '../../lib/services/types';

/**
 * The oldest app the Hub works with, when this app is older (docs/API.md 1.1,
 * `min_app_version`); null when it is not, or when the Hub does not say. Both must be plain
 * `x.y.z`, as the releases are: {@link compareVersions} reads `4.1.0-rc.1` as newer than `4.1.0`.
 */
export function requiredAppVersion(health: HealthResponse, appVersion: string): string | null {
  const minimum = health.min_app_version;
  return minimum && compareVersions(appVersion, minimum) < 0 ? minimum : null;
}

/** Reads `/health`, which needs no sign-in, for the version the Hub asks of this app. */
export async function readRequiredAppVersion(
  http: Pick<HubHttpClient, 'get'>,
  appVersion: string,
): Promise<string | null> {
  const health = await http.get<HealthResponse>('/health', { auth: false, timeoutMs: 5000 });
  return requiredAppVersion(health, appVersion);
}
