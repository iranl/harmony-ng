import { describe, expect, it } from 'vitest';
import { layerSources } from './layer-sources';

const toggle = (layer?: string) => ({
  action: 'layer_toggle',
  ...(layer ? { layer } : {}),
  on: { deviceId: '3', command: 'Green' },
});
const command = { action: 'device_cmd', deviceId: '2', command: 'Up' };

describe('layerSources', () => {
  const activities = {
    '-1': { settings: toggle(), guide: toggle(), red: toggle('tv') },
    '1': { settings: toggle(), guide: command, blue: { ...command, longPress: toggle() } },
    '2': { red: toggle('tv'), green: { ...command, doublePress: toggle('tv') } },
    '3': { favorites: [{ action: 'layer_toggle' }] },
  };

  it('finds the toggles naming no layer for an activity’s own, with those of every activity it leaves out', () => {
    expect(layerSources(activities, '', '1')).toEqual([
      { key: 'settings', activities: ['1'] },
      { key: 'blue', activities: ['1'] },
    ]);
    // guide is bound in 1 to a command, so the toggle of every activity is not its own there, and
    // red names a layer
    expect(layerSources(activities, '', '1').map(({ key }) => key)).not.toContain('guide');
    expect(layerSources(activities, '', '2').map(({ key }) => key)).toEqual(['settings', 'guide']);
  });

  it('finds the toggles naming a layer in every activity, its long and double presses too', () => {
    expect(layerSources(activities, 'tv', '1')).toEqual([
      { key: 'red', activities: ['2', '-1'] },
      { key: 'green', activities: ['2'] },
    ]);
    expect(layerSources(activities, 'amp', '1')).toEqual([]);
  });

  it('reads no map as no keys', () => {
    expect(layerSources(undefined, '', '1')).toEqual([]);
    expect(layerSources({}, 'tv', '1')).toEqual([]);
  });
});
