import { setLocale } from '@ui/lib/i18n/index.svelte';
import type { ResultError } from './backend';
import { errorText, scriptText, stepLabel } from './messages';

const STOP = { key: 'stop.timeout', params: { tool: 'deploy_hub.py', seconds: 60 } };

describe('scriptText', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('shows the window’s text for the key, filled with the params', async () => {
    await setLocale('fr');
    expect(scriptText('Root SSH works at h', 'root.done', { ip: '192.0.2.1' })).toBe(
      'L’accès root en SSH fonctionne à 192.0.2.1',
    );
    expect(scriptText('x', 'error.root_failed', { status: 2 })).toContain('code de sortie 2');
    await setLocale('de');
    expect(scriptText('Looking for the Hub', 'detect.looking')).toBe('Hub wird gesucht');
  });

  it('translates a param that is a message itself', async () => {
    await setLocale('fr');
    expect(scriptText('Cancelled: …', 'error.cancelled_stop', { stop: STOP })).toBe(
      'Annulé : deploy_hub.py n’a pas terminé son étape en 60 s et a été arrêté net : le Hub peut être à moitié installé.',
    );
  });

  it('shows the installer’s English when it cannot translate, never a blank or a key', async () => {
    await setLocale('fr');
    const english = 'A newer installer’s text';
    for (const [key, params] of [
      [undefined, undefined],
      ['detect.newer', undefined],
      ['newer', undefined],
      ['detect', undefined],
      ['script.detect.looking', undefined],
      ['detect.constructor', undefined],
      // a placeholder without its param, or a param the window cannot show
      ['root.done', undefined],
      ['root.done', { ip: true }],
      ['root.done', { ip: { text: 'h' } }],
      ['error.cancelled_stop', { stop: { key: 'stop.newer' } }],
      ['error.cancelled_stop', { stop: { key: 'stop.timeout', params: { tool: 'x' } } }],
    ] as const) {
      expect(scriptText(english, key, params), String(key)).toBe(english);
    }
  });
});

describe('errorText', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  const error: ResultError = {
    step: 'verify',
    code: 'verify_failed',
    message: 'The web UI does not answer on h:8089.',
    key: 'error.verify_web',
    params: { ip: 'h', port: 8089 },
    hint: 'Wait a minute.',
    hint_key: 'hint.verify_web',
  };

  it('translates the message and the hint, each by its own key', async () => {
    await setLocale('de');
    expect(errorText(error)).toEqual({
      message: 'Die Weboberfläche antwortet nicht unter h:8089.',
      hint: 'Warten Sie eine Minute und öffnen Sie sie im Browser; sehen Sie sich /tmp/harmony-init.log auf dem Hub an.',
    });
  });

  it('has no hint when the installer sent none, and English for what it cannot translate', async () => {
    await setLocale('de');
    const noHint: ResultError = { ...error, hint: undefined, hint_key: undefined };
    expect(errorText({ ...noHint, key: 'error.newer' })).toEqual({ message: error.message });
    expect(errorText({ ...error, hint_key: undefined }).hint).toBe('Wait a minute.');
  });
});

describe('stepLabel', () => {
  it('names a step for the device it installs', () => {
    expect(stepLabel('detect', 'hub')).toBe('Find the Hub');
    expect(stepLabel('detect', 'remote')).toBe('Find the remote');
    expect(stepLabel('kernel6', 'remote')).toBe('Linux 6.18 system');
  });
});
