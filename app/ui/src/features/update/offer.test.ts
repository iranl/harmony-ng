import { describe, expect, it } from 'vitest';
import { rolledBackReason } from './offer';

describe('rolledBackReason', () => {
  it.each([
    ['hub_daemon', 'The Hub software did not start or stopped answering.'],
    ['hub_rf', 'The part that talks to the Harmony remotes did not work.'],
    ['hub_btstack', 'Bluetooth did not work.'],
    ['restarts', 'A part of the Hub software kept restarting.'],
    [
      'starts',
      'The Hub was started three times before the new version had worked for long enough.',
    ],
    ['files', 'Not every file of the new version could be installed.'],
    ['a_newer_reason', 'The new version did not work properly.'],
    ['', 'The new version did not work properly.'],
  ])('says %s in plain words', (reason, text) => {
    expect(rolledBackReason({ version: '4.1.0', to: '4.0.0', reason })).toBe(text);
  });
});
