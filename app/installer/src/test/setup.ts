// The DOM matchers (toBeInTheDocument...), typed for this app's Vitest.
import '@testing-library/jest-dom/vitest';
import { setLocale } from '@ui/lib/i18n/index.svelte';

// The window loads a language before it mounts (src/main.ts): the tests read English.
await setLocale('en');
localStorage.clear();
