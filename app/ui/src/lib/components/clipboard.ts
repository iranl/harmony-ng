/**
 * Copies text from a click handler; resolves to true when something was copied.
 *
 * The Clipboard API exists only in a secure context (HTTPS or localhost), and the Hub serves the
 * app over plain HTTP: there a selection and `execCommand('copy')` do it, which browsers still
 * allow from a click (android-app/src/clipboard.js does the same).
 */
export async function copyText(text: string): Promise<boolean> {
  if (!text) return false;
  // Only in a secure context: elsewhere an API that exists but rejects would spend the click's
  // user activation while awaiting, and the fallback would then fail too.
  if (window.isSecureContext && navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return true;
    } catch {
      // permission denied: try the fallback
    }
  }
  const area = document.createElement('textarea');
  area.value = text;
  area.readOnly = true;
  area.setAttribute('aria-hidden', 'true');
  area.tabIndex = -1;
  // Off screen, so that focusing it does not scroll the page on a phone.
  area.style.cssText = 'position:fixed;top:-9999px;left:-9999px;opacity:0';
  document.body.appendChild(area);
  area.focus();
  area.select();
  try {
    return document.execCommand('copy');
  } catch {
    return false;
  } finally {
    area.remove();
  }
}
