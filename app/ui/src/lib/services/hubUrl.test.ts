import { describe, expect, it } from 'vitest';
import { normalizeHubUrl } from './hubUrl';

describe('normalizeHubUrl', () => {
  it.each([
    ['192.168.1.20', 'http://192.168.1.20:8089'],
    [' hub.local:8090 ', 'http://hub.local:8090'],
    ['http://192.168.1.20:8089/', 'http://192.168.1.20:8089'],
    ['https://hub.example.com', 'https://hub.example.com'],
    ['HTTP://Hub.Local', 'http://hub.local'],
    ['[fd00::1]', 'http://[fd00::1]:8089'],
    ['hub.local:80', 'http://hub.local'],
    ['10.0.0.5:80/', 'http://10.0.0.5'],
    ['[fd00::1]:80', 'http://[fd00::1]'],
  ])('takes %s as %s', (address, url) => {
    expect(normalizeHubUrl(address)).toBe(url);
  });

  it.each(['', '   ', 'ftp://hub', 'hub/app/', 'hub?x=1', 'hub#top', 'user:pw@hub', 'http://'])(
    'refuses %j',
    (address) => {
      expect(normalizeHubUrl(address)).toBeNull();
    },
  );
});
