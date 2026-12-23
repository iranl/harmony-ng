// The saved theme on <html> before the first paint, so Dark or Signature on a light system (or Light on a
// dark one) does not flash the other theme while the app loads. A classic script in <head>: the
// CSP rules out an inline one. initTheme() (src/lib/design/theme.svelte.ts) takes over once the
// app runs; "system" is left to the media query in tokens.css.
try {
  const theme = localStorage.getItem('harmony-ng.theme');
  if (
    theme === 'signature' ||
    theme === 'signature-glass' ||
    theme === 'dark' ||
    theme === 'light'
  ) {
    document.documentElement.dataset.theme = theme;
    document.documentElement.style.colorScheme = theme === 'light' ? 'light' : 'dark';
  }
} catch {
  // Storage blocked: the media query decides, as before.
}
