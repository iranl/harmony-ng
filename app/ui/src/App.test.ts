import { render, screen } from '@testing-library/svelte';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import App from './App.svelte';

vi.mock('./lib/services/hub.svelte', () => ({
  getHub: () => ({
    connection: 'connected',
    snapshot: null,
    activityState: null,
    activityProgress: null,
    sleepTimer: null,
    configChanged: null,
    configRevisions: {},
    staleFiles: [],
    markFresh: vi.fn(),
    start: vi.fn(),
    dispose: vi.fn(),
    retry: vi.fn(),
    requireSignIn: vi.fn(),
  }),
}));

beforeEach(() => {
  window.history.replaceState(null, '', '#/remote');
  Object.defineProperty(window, 'matchMedia', {
    configurable: true,
    value: () => ({ matches: false, addEventListener: () => {}, removeEventListener: () => {} }),
  });
});

describe('App', () => {
  it('mounts the application shell on the Remote tab', async () => {
    render(App);

    expect(await screen.findByRole('heading', { name: 'Remote' })).toBeTruthy();
    expect(screen.getByRole('navigation', { name: 'Primary' })).toBeTruthy();
  });
});
