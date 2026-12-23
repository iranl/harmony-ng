import { describe, expect, it } from 'vitest';
import type { OnlineIconItem } from '../../../lib/icons/onlineCatalog';
import type { DeviceCommand } from '../../../lib/services/types';
import {
  buildIconIndex,
  iconKey,
  matchChannelIcon,
  channelFavorite,
  channelKeys,
  channelSteps,
  favoritesRoom,
  hasChannelMacro,
  importedFavorites,
  maxChannelDigits,
  parseChannelList,
  planChannels,
} from './favorites-import';

const digitCommands: DeviceCommand[] = Array.from({ length: 10 }, (_, d) => ({
  name: `Number${d}`,
  id: `n${d}`,
}));
const enterCommand: DeviceCommand = { name: 'Enter', id: 'ent' };

describe('parseChannelList', () => {
  it('reads number, name and icon in any separator, and skips a header and comments', () => {
    const lines = parseChannelList(
      'Number,Name\n101,BBC One,bbc_one\n# comment\n\n102;"ITV"\n103\tChannel 4\n104 | Film4',
    );
    expect(lines).toEqual([
      { line: 2, channel: '101', label: 'BBC One', icon: 'bbc_one' },
      { line: 5, channel: '102', label: 'ITV' },
      { line: 6, channel: '103', label: 'Channel 4' },
      { line: 7, channel: '104', label: 'Film4' },
    ]);
  });

  it('takes name before number, "Ch" prefixes and a space between number and name', () => {
    expect(parseChannelList('BBC Two,102\nCh 7,Seven\n8 Eight')).toEqual([
      { line: 1, channel: '102', label: 'BBC Two' },
      { line: 2, channel: '7', label: 'Seven' },
      { line: 3, channel: '8', label: 'Eight' },
    ]);
  });

  it('reports a line without a number and drops an icon that is no id', () => {
    expect(parseChannelList('101,One\nNews only,\n102,Two,https://x/y.png')).toEqual([
      { line: 1, channel: '101', label: 'One' },
      { line: 2, channel: '', label: 'News only' },
      { line: 3, channel: '102', label: 'Two' },
    ]);
  });

  it('reads an M3U playlist by tvg-chno', () => {
    const m3u =
      '#EXTM3U\n#EXTINF:-1 tvg-chno="5" tvg-logo="http://l/5.png",Channel 5\nhttp://s/5\n' +
      '#EXTINF:-1,No Number\nhttp://s/x';
    expect(parseChannelList(m3u)).toEqual([
      { line: 2, channel: '5', label: 'Channel 5' },
      { line: 4, channel: '', label: 'No Number' },
    ]);
  });

  it('cuts a long label to 32 characters', () => {
    const [line] = parseChannelList(`1,${'x'.repeat(40)}`);
    expect(line!.label).toHaveLength(32);
  });
});

describe('planChannels', () => {
  it('marks missing numbers, duplicates, numbers too long and lines past the room', () => {
    const lines = parseChannelList(
      `1,A\nB,\n1,A again\n${'9'.repeat(maxChannelDigits(true) + 1)},Long\n2,B\n3,C`,
    );
    expect(planChannels(lines, 2, true).map((line) => line.problem)).toEqual([
      null,
      'no_number',
      'duplicate',
      'too_long',
      null,
      'over_limit',
    ]);
  });

  it('counts the room from the present favourites unless they are replaced', () => {
    expect(favoritesRoom(40, false)).toBe(8);
    expect(favoritesRoom(40, true)).toBe(48);
    expect(favoritesRoom(50, false)).toBe(0);
  });
});

describe('channel sequences', () => {
  it('finds the digit and Enter commands by the Hub names', () => {
    const keys = channelKeys([...digitCommands, enterCommand]);
    expect(keys.digits?.map((c) => c.name)).toEqual(digitCommands.map((c) => c.name));
    expect(keys.enter?.name).toBe('Enter');
    expect(channelKeys([{ name: '0' }, { name: '1' }]).digits).toBeNull();
    // a sequence never counts as a digit
    expect(
      channelKeys([{ name: '5', transport: 'macro' }, ...digitCommands.slice(0, 5)]).digits,
    ).toBeNull();
  });

  it('sends each digit with a wait between, then Enter', () => {
    const steps = channelSteps('12', digitCommands, enterCommand);
    expect(steps.map((s) => (s.type === 'delay' ? `wait ${s.delay}` : s.command))).toEqual([
      'Number1',
      'wait 300',
      'Number2',
      'wait 300',
      'Enter',
    ]);
    expect(steps.length).toBeLessThanOrEqual(32);
    expect(
      channelSteps('9'.repeat(maxChannelDigits(true)), digitCommands, enterCommand).length,
    ).toBeLessThanOrEqual(32);
    expect(
      channelSteps('9'.repeat(maxChannelDigits(false)), digitCommands, null).length,
    ).toBeLessThanOrEqual(32);
  });

  it('finds a sequence an earlier import made, and not one that sends other keys', () => {
    const steps = channelSteps('7', digitCommands, null);
    const made: DeviceCommand = { name: 'Channel 7', transport: 'macro', macroSteps: steps };
    expect(hasChannelMacro([made], '7', steps)).toBe(true);
    expect(hasChannelMacro([made], '7', channelSteps('7', digitCommands, enterCommand))).toBe(
      false,
    );
    expect(hasChannelMacro([{ ...made, transport: undefined }], '7', steps)).toBe(false);
  });

  it('binds a favourite to the sequence and appends or replaces', () => {
    const favorite = channelFavorite(
      { line: 1, channel: '101', label: 'BBC One', icon: 'bbc' },
      'd1',
    );
    expect(favorite).toEqual({
      label: 'BBC One',
      deviceId: 'd1',
      command: 'Channel 101',
      icon: 'bbc',
    });
    const current = [{ label: 'Old' }];
    expect(importedFavorites(current, [favorite], false)).toEqual([...current, favorite]);
    expect(importedFavorites(current, [favorite], true)).toEqual([favorite]);
  });
});

describe('catalog icon match', () => {
  const item = (source: OnlineIconItem['source'], id: string, name: string, country?: string) =>
    ({
      source,
      id,
      name,
      url: `https://x/${id}.png`,
      ...(country && { country }),
    }) as OnlineIconItem;
  const ukOne = item('tv-logos', 'united-kingdom/bbc-one-uk', 'Bbc One', 'united-kingdom');
  const auOne = item('tv-logos', 'australia/bbc-one-au', 'Bbc One', 'australia');
  const piconOne = item('picons', 'bbcone', 'Bbcone');
  const earthHd = item('tv-logos', 'australia/bbc-earth-hd-au', 'Bbc Earth Hd', 'australia');
  const netflix = item('simple-icons', 'netflix', 'Netflix');
  const index = buildIconIndex([auOne, ukOne, piconOne, earthHd, netflix]);

  it('compares names by their letters and digits', () => {
    expect(iconKey('  BBC One  ')).toBe('bbcone');
    expect(iconKey('Arte & Co+')).toBe('arteandcoplus');
    expect(iconKey('Télé Québec')).toBe('telequebec');
  });

  it('prefers a TV logo of the chosen country, then a picon', () => {
    expect(matchChannelIcon(index, 'BBC One', 'united-kingdom')).toBe(ukOne);
    expect(matchChannelIcon(index, 'BBC One', 'australia')).toBe(auOne);
    expect(matchChannelIcon(index, 'BBC One')).not.toBe(netflix);
    expect(matchChannelIcon(index, 'bbc-one', 'germany')).toBe(piconOne);
  });

  it('matches a whole name only, with or without a quality ending', () => {
    expect(matchChannelIcon(index, 'BBC One HD', 'united-kingdom')).toBe(ukOne);
    expect(matchChannelIcon(index, 'BBC Earth')).toBe(earthHd);
    expect(matchChannelIcon(index, 'Netflix')).toBe(netflix);
    expect(matchChannelIcon(index, 'BBC')).toBeNull();
    expect(matchChannelIcon(index, 'One')).toBeNull();
  });
});
