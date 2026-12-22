import { describe, expect, it } from 'vitest';
import { webSocketUrlFromBase } from './wsUrl';

describe('webSocketUrlFromBase', () => {
  it('builds the same-origin URL from the page location', () => {
    expect(webSocketUrlFromBase('', { protocol: 'https:', host: 'hub.example:8089' })).toBe(
      'wss://hub.example:8089/ws',
    );
    expect(webSocketUrlFromBase('', { protocol: 'http:', host: 'hub.example:8089' })).toBe(
      'ws://hub.example:8089/ws',
    );
  });

  it('converts a Hub origin to its socket URL', () => {
    expect(webSocketUrlFromBase('http://192.0.2.20:8089/')).toBe('ws://192.0.2.20:8089/ws');
  });
});
