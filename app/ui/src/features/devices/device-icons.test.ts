import { describe, expect, it } from 'vitest';
import { deviceIconPaths } from '../../lib/icons/item-icons';
import { deviceIconChoices, deviceIconName, drawDeviceIcon } from './device-icons';

describe('device icons', () => {
  it('offers the 23 icons of the legacy device wizard, brands by their name', () => {
    const choices = deviceIconChoices();

    expect(choices).toHaveLength(23);
    expect(choices.slice(0, 3).map((choice) => choice.label)).toEqual([
      'TV / display',
      'AV receiver / amplifier',
      'Soundbar / speaker',
    ]);
    expect(deviceIconName('apple')).toBe('Apple TV');
  });

  it('names an icon the list lacks by its file name', () => {
    expect(deviceIconName('custom_living-lamp.png')).toBe('Living lamp');
    expect(deviceIconName('bulb_on.png')).toBe('Bulb on');
  });

  it('draws a stored file by its own name, the generic device when it names nothing', () => {
    expect(drawDeviceIcon('bulb_on.png')).toEqual(drawDeviceIcon('light'));
    expect(drawDeviceIcon('custom_x.png')).toEqual(deviceIconPaths({ icon: '', name: 'Device' }));
  });

  it('draws each icon as the remotes do, the generic device for one they have no picture for', () => {
    const choices = deviceIconChoices();
    const paths = (key: string) => choices.find((choice) => choice.key === key)!.paths;

    expect(paths('plug')).toEqual(paths('generic'));
    expect(paths('tv')).not.toEqual(paths('generic'));
    expect(paths('heos')).toEqual(paths('receiver'));
  });
});
