// The saved theme on <html> before the first paint, so Dark or Signature on a light system (or Light on a
// dark one) does not flash the other theme while the app loads. A classic script in <head>: the
// CSP rules out an inline one. initTheme() (src/lib/design/theme.svelte.ts) takes over once the
// app runs; "system" is left to the media query in tokens.css.
// An app theme plugin ("plugin:<id>") comes from the copy the app saved when it last applied it
// (harmony-ng.theme-plugin): its base theme and its tokens. The app saves only values it has
// checked (src/lib/design/app-theme.ts); the character set and the functions are checked again
// here, since anything in storage could have been changed.
try {
  const root = document.documentElement;
  const theme = localStorage.getItem('harmony-ng.theme');
  if (
    theme === 'signature' ||
    theme === 'signature-glass' ||
    theme === 'dark' ||
    theme === 'light'
  ) {
    root.dataset.theme = theme;
    root.style.colorScheme = theme === 'light' ? 'light' : 'dark';
  } else if (theme && theme.startsWith('plugin:')) {
    const saved = JSON.parse(localStorage.getItem('harmony-ng.theme-plugin') || 'null');
    if (
      saved &&
      'plugin:' + saved.id === theme &&
      (saved.base === 'dark' || saved.base === 'light') &&
      saved.tokens &&
      typeof saved.tokens === 'object'
    ) {
      root.dataset.theme = saved.base;
      root.style.colorScheme = saved.base;
      for (const name of Object.keys(saved.tokens)) {
        const value = saved.tokens[name];
        if (
          /^--[a-z][a-z0-9-]{0,45}$/.test(name) &&
          typeof value === 'string' &&
          /^[A-Za-z0-9#%.,()/ -]{1,64}$/.test(value) &&
          (value.match(/[A-Za-z-]*\(/g) || []).every((f) => /^(rgb|rgba|hsl|hsla)\($/i.test(f))
        ) {
          root.style.setProperty(name, value);
        }
      }
    }
  }
} catch {
  // Storage blocked or a damaged copy: the media query decides, as before.
}
