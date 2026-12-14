/** The public AutoFill name is password-manager metadata only, including
 *  when a restored origin or a caller-provided socket bypasses the picker. */
export function isHubDestination(input: string): boolean {
  try {
    const url = new URL(input, globalThis.location?.href || 'http://localhost/');
    return (
      ['http:', 'https:', 'ws:', 'wss:'].includes(url.protocol) &&
      !url.username &&
      !url.password &&
      url.hostname.toLowerCase().replace(/\.+$/, '') !== 'harmony-ng.downwithmusk.ca'
    );
  } catch {
    return false;
  }
}
