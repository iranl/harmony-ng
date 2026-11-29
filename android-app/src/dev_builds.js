/**
 * Development builds (docs/DEV_BUILDS.md) in the legacy web UI: the update channel select, the
 * build picker and the "ask the Hub" rule. No DOM of its own except the options it fills, so a
 * test runs it in Node.
 *
 * One rule: when the Hub follows a development channel or runs a development build, every "is
 * there an update" answer is the Hub's own (update-status update_available). The browser reads
 * no branch then: a development build has a fourth version field, and the way back to a release
 * is a lower version, which a "newer" comparison never offers.
 */

export const DEV_CHANNELS = ['nightly', 'pr', 'branch'];

/** The channel kind the Hub reports: stable, beta, nightly, pr or branch */
export function channelKind(st) {
  const c = st?.channel;
  return ['stable', 'beta', ...DEV_CHANNELS].includes(c) ? c : 'stable';
}

/** The select value for a channel: pull request and branch builds share "dev" (the picker) */
export function channelSelectValue(st) {
  const k = channelKind(st);
  return k === 'pr' || k === 'branch' ? 'dev' : k;
}

/** A version with a fourth field is a development build */
export function isDevVersion(v) {
  return /^\d+\.\d+\.\d+\.\d+/.test(String(v || '').replace(/^v/, ''));
}

/** Whether the Hub, not the browser, answers "is there an update" (see the top) */
export function devInvolved(st) {
  if (!st) return false;
  return DEV_CHANNELS.includes(st.channel) || Boolean(st.build?.dev) ||
    isDevVersion(st.current_version || st.version);
}

/** A development build installed, the Hub on stable or beta, nothing offered: the way back needs a
 * release not older than the build's base, which the channel does not have yet (the base is a
 * pre-release). The text that replaces "up to date" then, else '' (ota_no_way_back on the Hub).
 * format: the translation function with parameters (tf of i18n.js, passed in: no import here). */
export function noWayBackText(st, format) {
  if (!st || st.update_available) return '';
  if (st.channel !== 'stable' && st.channel !== 'beta') return '';
  const v = String(st.current_version || st.version || '').replace(/^v/, '');
  if (!isDevVersion(v)) return '';
  return format('update_no_way_back', { version: v, base: v.split('.').slice(0, 3).join('.') });
}

/** The request body of POST /api/update-channel for a select or picker value */
export function channelRequest(value) {
  const v = String(value || '');
  if (v === 'stable' || v === 'beta' || v === 'nightly') return { channel: v };
  const pr = /^pr:([1-9][0-9]{0,5})$/.exec(v);
  if (pr) return { channel: 'pr', pr: Number(pr[1]) };
  const br = /^branch:([A-Za-z0-9][A-Za-z0-9._-]{0,63})$/.exec(v);
  if (br && !br[1].includes('..')) return { channel: 'branch', branch: br[1] };
  return null;
}

/** One line of plain text for a build of GET /api/update-dev-builds (shown as text only) */
export function devBuildLabel(b, fmt) {
  const what = b.kind === 'pr' ? fmt('update_dev_build_pr', { pr: b.pr })
    : b.kind === 'branch' ? fmt('update_dev_build_branch', { branch: b.branch || b.folder || '' })
      : fmt('update_dev_build_nightly', {});
  const sha = b.sha ? ` ${String(b.sha).slice(0, 7)}` : '';
  const title = b.title && b.kind === 'pr' ? `: ${b.title}` : '';
  return `${what}, v${b.version}${sha}${title}`;
}

/** The pull request and branch builds as options of a select (textContent only, never HTML) */
export function fillDevBuildSelect(select, builds, fmt, selectedValue = '') {
  while (select.firstChild) select.removeChild(select.firstChild);
  let n = 0;
  for (const b of builds || []) {
    if (b?.kind !== 'pr' && b?.kind !== 'branch') continue;
    if (!channelRequest(b.channel)) continue;
    const o = document.createElement('option');
    o.value = b.channel;
    o.textContent = devBuildLabel(b, fmt);
    if (b.channel === selectedValue) o.selected = true;
    select.appendChild(o);
    n++;
  }
  return n;
}

/** The installed build in words (update-status "build"), '' for a release */
export function installedBuildText(build, fmt) {
  if (!build || !build.dev) return '';
  const what = build.kind === 'pr' && build.pr ? fmt('update_dev_build_pr', { pr: build.pr })
    : build.kind === 'branch' && build.branch ? fmt('update_dev_build_branch', { branch: build.branch })
      : fmt('update_dev_build_nightly', {});
  return fmt('update_dev_installed', { build: `${what}, v${build.version || ''} (${build.commit || '?'})` });
}
