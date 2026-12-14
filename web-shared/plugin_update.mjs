// A release has one checksum, even when the browser has to relay its bytes.
// A refresh failure must never enter the download fallback and install twice.
export async function installRelease(client, release, { current, refresh, fallback, t, previous = [] }) {
  const { id, version, download_url: url, sha256: sha = '' } = release;
  const uncertain = () => new Error(t('plg_lib_unconfirmed'));
  const check = () => { if (!current()) throw uncertain(); };
  if (!id || typeof version !== 'string' || !version.trim() || !/^https?:\/\//.test(url) || (sha && !/^[a-f0-9]{64}$/i.test(sha))) throw uncertain();
  const matches = rows => Array.isArray(rows) ? rows.filter(row => row?.id === id) : [];
  const before = matches(previous);
  if (before.length > 1 || before[0]?.update_pending === true) throw uncertain();
  check();
  let reply, relayed = false;
  try {
    reply = await client.installPlugin(url, false, sha);
  } catch (error) {
    // Only 502 means the Hub failed to obtain the archive. In particular, a
    // timeout, an update refusal or a space error might not be safe to retry.
    if (error.status !== 502 || !sha) throw error;
    check();
    fallback();
    const response = await fetch(url, { credentials: 'omit', referrerPolicy: 'no-referrer' });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const blob = await response.blob();
    if (blob.size > 1024 * 1024) throw new Error(t('plg_upload_too_large'));
    const encoded = await new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(reader.result.split(',')[1]);
      reader.onerror = reader.onabort = () => reject(uncertain());
      reader.readAsDataURL(blob);
    });
    check();
    if (!encoded) throw uncertain();
    reply = await client.installPlugin(encoded, false, sha);
    relayed = true;
  }
  check();
  if (reply?.error) throw new Error(reply.error);
  if (reply?.ok !== true || reply.error != null || reply.success === false) throw uncertain();
  // Reuse the inventory reload the view already needs. Do not poll the Hub.
  let rows;
  try { rows = await refresh(); } catch { throw uncertain(); }
  check();
  const found = matches(rows);
  if (found.length !== 1 || found[0].version !== version
      || found[0].compatible === false || found[0].update_pending === true) throw uncertain();
  const prior = before[0], installed = found[0];
  if (prior?.running === true && installed.running !== true) throw uncertain();
  if (prior?.enabled === false && (installed.enabled !== false || installed.running !== false)) throw uncertain();
  if (prior?.enabled === true && prior.stopped === true && prior.running === false &&
      (installed.enabled !== true || installed.stopped !== true || installed.running !== false)) throw uncertain();
  return relayed;
}
