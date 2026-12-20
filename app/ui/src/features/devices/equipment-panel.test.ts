import { describe, expect, it } from 'vitest';
import type { Device } from '../../lib/services/types';
import { equipmentKind, equipmentPath, panelFor, stepsFor } from './equipment-panel';

function device(commands: Device['commands'], model = ''): Device {
  return { name: 'Equipment', model, id: 'd/1', type: 'IR', commands };
}
describe('IR equipment panels', () => {
  it('derives an unfamiliar receiver from its features without inserting any extra commands', () => {
    const d = device([
      'AmpMenu',
      'InputBd/Dvd',
      'InputTv',
      'InputMediaBox',
      'Movie',
      'Music',
      'Game',
      '2Ch/Multi',
      'PureDirect',
      'VolumeUp',
      'VolumeDown',
      'Mute',
      'UserFunction',
    ]);
    const p = panelFor(d)!;
    expect(p.kind).toBe('receiver');
    expect(p.sections.find((s) => s.group === 'sources')?.keys.map((c) => c.label)).toEqual([
      'BD / DVD',
      'TV',
      'Media Box',
    ]);
    expect(p.sections.find((s) => s.group === 'sound')?.keys.map((c) => c.label)).toEqual([
      'Movie',
      'Music',
      'Game',
      '2 Ch/Multi',
      'Pure Direct',
    ]);
    expect(p.sections.flatMap((s) => s.keys.map((k) => k.slot)).sort((a, b) => a - b)).toEqual(
      d.commands.map((_, i) => i),
    );
  });
  it('keeps an imported input name and the exact command, even with a competing network transport', () => {
    const ir = { id: 'i1', name: 'Cinema', transport: 'ir', raw: 'test' };
    const d = {
      ...device([
        { name: 'Cinema', id: 'n1', transport: 'http' },
        ir,
        { name: 'Scene', transport: 'macro' },
      ]),
      type: 'Combined',
      transports: ['ir', 'http'],
      inputs: [{ name: 'Turntable', command: 'Cinema' }],
    };
    const p = panelFor(d)!;
    expect(p.count).toBe(1);
    expect(p.sections[0].group).toBe('sources');
    expect(p.sections[0].keys[0].label).toBe('Turntable');
    expect(p.sections[0].keys[0].command).toBe(ir);
  });
  it('scopes secondary zone controls without taking over the main volume or mixing levels', () => {
    const p = panelFor(
      device(
        [
          'Zone2VolumeUp',
          'Zone2VolumeDown',
          'Zone3VolumeDown',
          'Zone2InputBD',
          'Vol+',
          'Vol-',
          'BassUp',
          'BassDown',
          'Subwoofer +',
          'Subwoofer -',
          'TrebleUp',
        ],
        'AVR-X',
      ),
    )!;
    const vol = p.sections.find((s) => s.group === 'volume')!;
    expect(vol.keys.map((k) => k.command.name)).toEqual(['Vol-', 'Vol+']);
    const levels = stepsFor(p.sections.find((s) => s.group === 'levels')!);
    expect(levels.rows.map((r) => r.name)).toEqual(['Bass', 'Subwoofer']);
    expect(levels.buttons.map((k) => k.command.name)).toEqual(['TrebleUp']);
    const zones = p.sections.filter((s) => s.group === 'zone');
    expect(zones.map((s) => s.zone)).toEqual(['2', '3']);
    expect(stepsFor(zones[0]).rows[0].down.command.name).toBe('Zone2VolumeDown');
    expect(stepsFor(zones[1]).rows).toHaveLength(0);
  });
  it('preserves overlapping aliases and does not manufacture missing directions', () => {
    const p = panelFor(
      device(['InputTV', 'Input TV', 'BassUp', 'Bass +', 'BassDown', 'VolumeUp']),
    )!;
    expect(p.sections.find((s) => s.group === 'sources')?.keys.map((k) => k.label)).toEqual([
      'InputTV',
      'Input TV',
    ]);
    expect(stepsFor(p.sections.find((s) => s.group === 'levels')!).rows).toHaveLength(0);
    expect(p.sections.find((s) => s.group === 'volume')?.keys).toHaveLength(1);
  });
  it('keeps every unfamiliar key and makes an uncluttered default for a sparse device', () => {
    const d = device(['Evening', 'Dim', 'Focus', 'Bright']);
    expect(panelFor(d)?.sections.map((s) => s.group)).toEqual(['other']);
    expect(equipmentPath(d)).toContain('/controls');
    const many = Array.from({ length: 500 }, (_, i) => '機能 ' + i);
    expect(
      panelFor(device(many))?.sections.flatMap((s) => s.keys.map((k) => k.command.name)),
    ).toEqual(many);
  });
  it('retains the standard remote for empty, Bluetooth, network, macro and plugin-only equipment', () => {
    for (const d of [
      device([]),
      device([{ name: 'Watch', transport: 'macro' }]),
      ...['BT', 'HTTP', 'HomeAssistant', 'plugin:apple-tv'].map((type) => ({
        ...device(['VolumeUp']),
        type,
      })),
    ]) {
      expect(panelFor(d)).toBeNull();
      expect(equipmentPath(d)).not.toContain('/controls');
    }
  });
  it('forms a spatial keypad only with a full set of navigation keys', () => {
    const d = device([
      'DirectionDown',
      'OK',
      'DirectionUp',
      'DirectionLeft',
      'DirectionRight',
      'Back',
    ]);
    const keys = stepsFor(panelFor(d)!.sections[0]);
    expect(keys.pad.map((c) => c.token)).toEqual([
      'directionup',
      'directionleft',
      'ok',
      'directionright',
      'directiondown',
    ]);
    expect(keys.buttons.map((c) => c.label)).toEqual(['Back']);
    d.commands.shift();
    expect(stepsFor(panelFor(d)!.sections[0]).pad).toHaveLength(0);
  });
  it.each([
    ['DynamicIris', 'projector'],
    ['TopMenu', 'disc'],
    ['PictureMode', 'display'],
    ['SoundMode', 'receiver'],
  ])('uses %s when the model is missing', (name, kind) => {
    expect(panelFor(device([name]))?.kind).toBe(kind);
  });

  it('splits CamelCase device types before matching kind', () => {
    expect(equipmentKind({ ...device([]), name: 'Living room', type: 'GameConsole' })).toBe(
      'console',
    );
    expect(equipmentKind({ ...device([]), name: 'Living room', type: 'MediaPlayer' })).toBe(
      'player',
    );
    expect(equipmentKind({ ...device([]), name: 'Living room', type: 'Television' })).toBe(
      'display',
    );
  });

  it('routes Subtitle/Subtitles/SubMenu to disc, DirecTV out of sound, and A/B/C/D off TV game controls', () => {
    const discPanel = panelFor(
      device(['Subtitle', 'Subtitles', 'SubMenu', 'Subwoofer +', 'Subwoofer -', 'SubLevelUp']),
    )!;
    expect(
      discPanel.sections.find((s) => s.group === 'disc')?.keys.map((k) => k.command.name),
    ).toEqual(['Subtitle', 'Subtitles', 'SubMenu']);
    expect(
      discPanel.sections.find((s) => s.group === 'levels')?.keys.map((k) => k.command.name),
    ).toEqual(['Subwoofer +', 'Subwoofer -', 'SubLevelUp']);

    const avrPanel = panelFor(device(['DirecTV', 'Direct', 'PureDirect'], 'AVR-X'))!;
    expect(
      avrPanel.sections.find((s) => s.group === 'sound')?.keys.map((k) => k.command.name),
    ).toEqual(['Direct', 'PureDirect']);

    const tvPanel = panelFor({ ...device(['A', 'B', 'C', 'D']), type: 'Television' })!;
    expect(tvPanel.sections.find((s) => s.group === 'game')).toBeUndefined();
    expect(
      tvPanel.sections.find((s) => s.group === 'other')?.keys.map((k) => k.command.name),
    ).toEqual(['A', 'B', 'C', 'D']);

    const consolePanel = panelFor({ ...device(['A', 'B', 'X', 'Y']), type: 'GameConsole' })!;
    expect(
      consolePanel.sections.find((s) => s.group === 'game')?.keys.map((k) => k.command.name),
    ).toEqual(['A', 'B', 'X', 'Y']);
  });
});
