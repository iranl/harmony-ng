import { describe, expect, it } from 'vitest';
import { deviceIconChoices, deviceIconName } from './device-icons';

describe('device icons', () => {
  it('offers the 23 icons of the legacy device wizard, brands by their name', () => {
    const choices = deviceIconChoices('tv');

    expect(choices).toHaveLength(23);
    expect(choices.slice(0, 3).map((choice) => choice.label)).toEqual([
      'TV / display',
      'AV receiver / amplifier',
      'Soundbar / speaker',
    ]);
    expect(deviceIconName('apple')).toBe('Apple TV');
  });

  it('keeps an icon the list lacks as the first choice, by its stored value', () => {
    const [current] = deviceIconChoices('custom_lamp.png');

    expect(current).toMatchObject({ key: 'custom_lamp.png', label: 'Current icon' });
    expect(deviceIconName('custom_lamp.png')).toBe('custom_lamp.png');
  });

  it('draws each icon as the remotes do, the generic device for one they have no picture for', () => {
    const choices = deviceIconChoices();
    const paths = (key: string) => choices.find((choice) => choice.key === key)!.paths;

    expect(paths('plug')).toEqual(paths('generic'));
    expect(paths('tv')).not.toEqual(paths('generic'));
    expect(paths('heos')).toEqual(paths('receiver'));
  });
});
