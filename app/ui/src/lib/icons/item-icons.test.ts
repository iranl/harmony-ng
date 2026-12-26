import appleLogo from '@phosphor-icons/core/assets/regular/apple-logo.svg?raw';
import devices from '@phosphor-icons/core/assets/regular/devices.svg?raw';
import fan from '@phosphor-icons/core/assets/regular/fan.svg?raw';
import gameController from '@phosphor-icons/core/assets/regular/game-controller.svg?raw';
import garage from '@phosphor-icons/core/assets/regular/garage.svg?raw';
import lightbulb from '@phosphor-icons/core/assets/regular/lightbulb.svg?raw';
import magicWand from '@phosphor-icons/core/assets/regular/magic-wand.svg?raw';
import power from '@phosphor-icons/core/assets/regular/power.svg?raw';
import speakerHifi from '@phosphor-icons/core/assets/regular/speaker-hifi.svg?raw';
import television from '@phosphor-icons/core/assets/regular/television.svg?raw';
import thermometer from '@phosphor-icons/core/assets/regular/thermometer-simple.svg?raw';
import { describe, expect, it } from 'vitest';
import { activityIconPaths, deviceIconPaths, ICON_KEYWORDS, iconKeyword } from './item-icons';
import { phosphorPaths } from './phosphor';

describe('iconKeyword', () => {
  it.each([
    ['tv', 'watchtv'],
    ['Living Room TV', 'watchtv'],
    ['watchtv_small.png', 'watchtv'],
    ['/data/assets/custom/apple.png', 'apple'],
    ['Apple TV', 'apple'],
    ['Apple Music', 'music'],
    ['Soundbar Audio', 'soundbar'],
    ['Projector TV', 'projector'],
    ['PS5', 'ps'],
    ['Fire TV Stick', 'firetv'],
    ['Fireplace', 'fireplace'],
    ['Denon AVR', 'receiver'],
    ['light', 'light'],
    ['All off', 'power'],
    ['Switch', 'switch'],
    ['switch_small.png', 'switch'],
    ['Nintendo Switch', 'switch'],
    ['Switch 2', 'switch'],
    ['Switch OLED', 'switch'],
    ['Switch Lite', 'switch'],
    ['Light Switch', 'light'],
  ])('reads %s as %s, as the remote does', (text, keyword) => {
    expect(iconKeyword(text)).toBe(keyword);
  });

  it.each([
    'Apps',
    'Upstairs',
    'Kitchen',
    '',
    'HDMI Switch',
    'Switchboard',
    'KVM Switch',
    'Shelly 1 Gen4 - Pedonale Switch Pedonale',
  ])('finds no keyword in "%s"', (text) => {
    expect(iconKeyword(text)).toBeNull();
  });
});

describe('deviceIconPaths', () => {
  it('draws the stored icon', () => {
    expect(deviceIconPaths({ icon: 'tv', name: 'Récepteur' })).toEqual(phosphorPaths(television));
    expect(deviceIconPaths({ icon: 'apple', name: 'Box' })).toEqual(phosphorPaths(appleLogo));
    expect(deviceIconPaths({ icon: 'light', name: 'Salon' })).toEqual(phosphorPaths(lightbulb));
  });

  it('draws from the name when no icon is stored, a generic device otherwise', () => {
    expect(deviceIconPaths({ name: 'Bedroom TV' })).toEqual(phosphorPaths(television));
    expect(deviceIconPaths({ icon: '', name: 'Kitchen' })).toEqual(phosphorPaths(devices));
  });

  const ha = (group: string, name = 'Zzz', icon?: string) =>
    deviceIconPaths({ type: 'HomeAssistant', group, name, icon });

  it.each([
    ['light', lightbulb],
    ['switch', power],
    ['fan', fan],
    ['media_player', speakerHifi],
    ['cover', garage],
    ['scene', magicWand],
    ['climate', thermometer],
  ])('draws a Home Assistant device of group %s from its group', (group, svg) => {
    expect(ha(group)).toEqual(phosphorPaths(svg));
  });

  it('draws a Home Assistant device from its group before its name', () => {
    expect(ha('switch', 'Shelly 1 Gen4 - Pedonale Switch Pedonale')).toEqual(phosphorPaths(power));
    expect(ha('scene', 'Scenes Living room')).toEqual(phosphorPaths(magicWand));
    expect(ha('light', 'Living TV light')).toEqual(phosphorPaths(lightbulb));
  });

  it('keeps a stored icon, and the name rules for another group or device type', () => {
    expect(ha('switch', 'Gate', 'tv')).toEqual(phosphorPaths(television));
    expect(ha('humidifier', 'Living TV')).toEqual(phosphorPaths(television));
    expect(ha('constructor', 'Kitchen')).toEqual(phosphorPaths(devices));
    expect(deviceIconPaths({ type: 'IR', group: 'light', name: 'Living TV' })).toEqual(
      phosphorPaths(television),
    );
  });
});

describe('activityIconPaths', () => {
  it('finds the icon as the Hub does: stored icon, then name, then type, then a TV', () => {
    const paths = (svg: string) => phosphorPaths(svg);
    expect(activityIconPaths({ icon: 'apple.png', name: 'Music' })).toEqual(paths(appleLogo));
    expect(
      activityIconPaths({ icon: '0F40F257-68C8-4F24-9561-3CB3441DA395', name: 'Music' }),
    ).toEqual(paths(appleLogo));
    expect(
      activityIconPaths({
        icon: '0F40F257-68C8-4F24-9561-3CB3441DA395_small.png',
        name: 'Music',
      }),
    ).toEqual(paths(appleLogo));
    expect(
      activityIconPaths({
        icon: '/assets/icons/3bf99e7b-9904-4afa-8d3d-7337cd8e9bfd_smallon.png',
        name: 'Chromecast Audio',
      }),
    ).toEqual(paths(television));
    expect(activityIconPaths({ icon: 'generic.png', name: 'Play the console' })).toEqual(
      paths(gameController),
    );
    expect(activityIconPaths({ name: 'Evening', type: 'PlayGame' })).toEqual(paths(gameController));
    expect(activityIconPaths({ name: 'Evening' })).toEqual(paths(television));
    // A name every object inherits is no stock image.
    expect(activityIconPaths({ icon: 'constructor', name: 'Evening' })).toEqual(paths(television));
  });

  it('lists the keywords in the order of the legacy picker', () => {
    expect(ICON_KEYWORDS).toHaveLength(27);
    expect(ICON_KEYWORDS.slice(0, 4)).toEqual(['watchtv', 'movie', 'music', 'game']);
  });
});
