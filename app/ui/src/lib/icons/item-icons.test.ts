import appleLogo from '@phosphor-icons/core/assets/regular/apple-logo.svg?raw';
import devices from '@phosphor-icons/core/assets/regular/devices.svg?raw';
import gameController from '@phosphor-icons/core/assets/regular/game-controller.svg?raw';
import lightbulb from '@phosphor-icons/core/assets/regular/lightbulb.svg?raw';
import television from '@phosphor-icons/core/assets/regular/television.svg?raw';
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
  ])('reads %s as %s, as the remote does', (text, keyword) => {
    expect(iconKeyword(text)).toBe(keyword);
  });

  it.each(['Apps', 'Upstairs', 'Kitchen', ''])('finds no keyword in "%s"', (text) => {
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
});

describe('activityIconPaths', () => {
  it('finds the icon as the Hub does: stored icon, then name, then type, then a TV', () => {
    const paths = (svg: string) => phosphorPaths(svg);
    expect(activityIconPaths({ icon: 'apple.png', name: 'Music' })).toEqual(paths(appleLogo));
    expect(
      activityIconPaths({ icon: '0F40F257-68C8-4F24-9561-3CB3441DA395', name: 'Music' }),
    ).toEqual(paths(appleLogo));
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
