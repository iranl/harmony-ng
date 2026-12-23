import { beforeEach, describe, expect, it } from 'vitest';
import { setLocale } from '../../lib/i18n/index.svelte';
import type { ActivityHelpDevice } from '../../lib/services/activities';
import { HubError } from '../../lib/services/http';
import { helpAmplifierFixture, helpTvFixture } from '../../test/fixtures/activityHelp';
import { deviceFixes, fixError } from './fixes';

const summary = (device: ActivityHelpDevice) =>
  deviceFixes(device).map(({ label, hint, needed }) => [label, hint, needed]);

describe('deviceFixes', () => {
  beforeEach(() => setLocale('en'));

  it('says what the state shows beside each fix', () => {
    expect(summary(helpTvFixture)).toEqual([
      ['It’s off', 'Already on', false],
      ['Switch to HDMI 1', 'Now on HDMI 2', true],
    ]);
    expect(
      summary({
        ...helpTvFixture,
        power: { ...helpTvFixture.power, observed: 'off', needed: true },
        input: { ...helpTvFixture.input, observed: 'HDMI 1', needed: false },
      }),
    ).toEqual([
      ['It’s off', 'Off', true],
      ['Switch to HDMI 1', 'Already selected', false],
    ]);
  });

  it('calls a state it cannot tell unknown, not a problem', () => {
    expect(summary(helpAmplifierFixture)).toEqual([['It’s off', 'State unknown', null]]);
  });

  it.each(['always_on', 'none'])('has no power fix for a device of kind %s', (kind) => {
    expect(
      deviceFixes({ ...helpAmplifierFixture, power: { ...helpAmplifierFixture.power, kind } }),
    ).toEqual([]);
  });
});

describe('fixError', () => {
  beforeEach(() => setLocale('en'));

  it.each([
    [409, 'Interlock busy', 'The Hub is still sending commands. Try again in a moment.'],
    [
      409,
      'Busy: device 3 is being powered',
      'The Hub is still sending commands. Try again in a moment.',
    ],
    [409, 'Activity is not running', 'This activity is no longer running.'],
    [
      409,
      'The command has no code to send',
      'The Hub did not do it: The command has no code to send',
    ],
    [503, 'Hub busy', 'The Hub did not do it: Hub busy'],
  ])('explains a %i "%s"', (status, reason, text) => {
    expect(fixError(new HubError('http', reason, { status }))).toBe(text);
  });
});
