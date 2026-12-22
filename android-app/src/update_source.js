/**
 * The update source (the Hub's update_repo setting): where version checks and the icon
 * archive come from. Empty means the official OTA branch.
 */
export const DEFAULT_OTA_URL = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4';
/** Pre-releases and drafts (the beta channel), and the v3 releases' branch (VERSION_V4 there). */
export const BETA_OTA_URL = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta';
export const V3_OTA_URL = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota';

/** The branches of the 64-bit time line (v4-time64, payload/source/ota_source.h): a Hub of that
 * platform refuses the v4 branches' manifests, so its official source is its own branch. */
export const T64_OTA_URL = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota4-time64';
export const T64_BETA_OTA_URL = 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng/ota-beta-time64';

let current = '';
let official = DEFAULT_OTA_URL;

const tidy = (url) => String(url || '')
  .trim()
  .replace(/\/+$/, '')
  .replace(/\/bin\/mips$/, '')
  .replace(/\/+$/, '')
  .replace(/^https:\/\/raw\.githubusercontent\.com\/iranl\/harmony-ng(?=\/|$)/, 'https://raw.githubusercontent.com/Harmony-NG/harmony-ng');

/** url: the Hub's update_repo setting. hubDefault: its update_repo_default (GET /api/settings),
 * the official stable branch of the Hub's platform; left out, the one known before is kept. */
export function setOtaSource(url, hubDefault) {
  current = typeof url === 'string' ? url.trim() : '';
  if (hubDefault !== undefined) official = tidy(hubDefault) === T64_OTA_URL ? T64_OTA_URL : DEFAULT_OTA_URL;
}

/** The official stable branch of the Hub's platform: ota4, or ota4-time64 on a v4-time64 Hub. */
export function officialSource() {
  return official;
}

/** The official beta branch of the Hub's platform: ota-beta, or ota-beta-time64. */
export function officialBetaSource() {
  return official === T64_OTA_URL ? T64_BETA_OTA_URL : BETA_OTA_URL;
}

/** An official stable branch of either platform (the field may show either): stored as empty,
 * so the Hub follows its own. */
export function isOfficialSource(url) {
  const u = tidy(url);
  return u === DEFAULT_OTA_URL || u === T64_OTA_URL;
}

/** The source without a trailing slash or the old /bin/mips suffix (update.sh strips it too). */
export function otaSource() {
  return tidy(current || official);
}

/** GitHub releases API of a raw.githubusercontent.com source; '' for any other mirror. */
export function githubReleasesApi(src = otaSource()) {
  const m = /^https:\/\/raw\.githubusercontent\.com\/([^/]+)\/([^/]+)\//.exec(src + '/');
  return m ? `https://api.github.com/repos/${m[1]}/${m[2]}/releases/latest` : '';
}
