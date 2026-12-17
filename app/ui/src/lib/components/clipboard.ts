import { FOCUS_TRAP_COMPANION } from './focus-trap';

/**
 * Copies text from a click handler; resolves to true when something was copied.
 *
 * The Clipboard API exists only in a secure context (HTTPS or localhost), and the Hub serves the
 * app over plain HTTP: there a selection and `execCommand('copy')` do it, which browsers still
 * allow from a click (android-app/src/clipboard.js does the same).
 *
 * Inside an open sheet or dialog the focus trap would pull the focus straight back from the
 * helper textarea, so `copy` then ran on an empty selection: it reported success and copied
 * nothing. The textarea is marked as a trap companion so that it keeps the focus, and a `copy`
 * listener writes the text itself, whatever ends up selected. The focus then goes back to where
 * it was: on <body>, Escape would no longer reach an open sheet.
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
  const previous = document.activeElement;
  const area = document.createElement('textarea');
  area.value = text;
  area.readOnly = true;
  area.setAttribute('aria-hidden', 'true');
  area.tabIndex = -1;
  area.setAttribute(FOCUS_TRAP_COMPANION, '');
  // Off screen, so that focusing it does not scroll the page on a phone.
  area.style.cssText = 'position:fixed;top:-9999px;left:-9999px;opacity:0';
  const onCopy = (event: ClipboardEvent): void => {
    if (!event.clipboardData) return;
    event.clipboardData.setData('text/plain', text);
    event.preventDefault();
  };
  document.body.appendChild(area);
  document.addEventListener('copy', onCopy, true);
  area.focus();
  area.select();
  try {
    return document.execCommand('copy');
  } catch {
    return false;
  } finally {
    document.removeEventListener('copy', onCopy, true);
    area.remove();
    if (previous instanceof HTMLElement) previous.focus({ preventScroll: true });
  }
}
