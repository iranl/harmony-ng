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
  decodeListFile,
  favoritesRoom,
  hasChannelMacro,
  importedFavorites,
  knownIcon,
  maxChannelDigits,
  parseChannelList,
  planChannels,
  replacesOtherMacro,
  splitFields,
} from './favorites-import';

const digitCommands: DeviceCommand[] = Array.from({ length: 10 }, (_, d) => ({
  name: `Number${d}`,
  id: `n${d}`,
}));
const enterCommand: DeviceCommand = { name: 'Enter', id: 'ent' };

describe('parseChannelList', () => {
  it('decides name,number once for the whole list', () => {
    expect(
      parseChannelList('BBC One,101\nChannel 4,104\nChannel 5,105').map((l) => [
        l.channel,
        l.label,
      ]),
    ).toEqual([
      ['101', 'BBC One'],
      ['104', 'Channel 4'],
      ['105', 'Channel 5'],
    ]);
  });

  it('reads "Ch N" as the number when a channel name is a number', () => {
    const read = (text: string) => parseChannelList(text).map((l) => [l.channel, l.label]);
    expect(read('Ch 1,ORF1\nCh 2,24\nCh 3,ZDF')).toEqual([
      ['1', 'ORF1'],
      ['2', '24'],
      ['3', 'ZDF'],
    ]);
  });

  it('lets plain numbers settle a tie with "Channel N", and does not guess a number from the name', () => {
    const read = (text: string) => parseChannelList(text).map((l) => [l.channel, l.label]);
    const channels = [
      ['104', 'Channel 4'],
      ['105', 'Channel 5'],
    ];
    expect(read('Channel 4,104\nChannel 5,105')).toEqual(channels);
    expect(read('Name,Number\nChannel 4,104\nChannel 5,105')).toEqual(channels);
    expect(read('BBC One,101\nITV,103\nChannel 5,5-1').map(([channel]) => channel)).toEqual([
      '101',
      '103',
      '',
    ]);
    expect(read('101,BBC One\n5-1,Channel 5').map(([channel]) => channel)).toEqual(['101', '']);
  });

  it('takes only the first line as a header', () => {
    expect(parseChannelList('BBC One\nITV\n101,One').map((l) => l.label)).toEqual([
      'BBC One',
      'ITV',
      'One',
    ]);
  });

  it('reads number, name and icon in any separator, and skips a header and comments', () => {
    expect(parseChannelList('Number,Name\n101,BBC One,bbc_one\n# comment\n\n102,"ITV"')).toEqual([
      { line: 2, channel: '101', label: 'BBC One', icon: 'bbc_one' },
      { line: 5, channel: '102', label: 'ITV' },
    ]);
    for (const separator of [';', '\t', ' | ']) {
      expect(parseChannelList(`103${separator}Channel 4\n104${separator}Film4`)).toEqual([
        { line: 1, channel: '103', label: 'Channel 4' },
        { line: 2, channel: '104', label: 'Film4' },
      ]);
    }
  });

  it('keeps a separator inside quotes and in a list of another separator', () => {
    expect(parseChannelList('101,"News, 24"\n102,"Say ""hi"""')).toEqual([
      { line: 1, channel: '101', label: 'News, 24' },
      { line: 2, channel: '102', label: 'Say "hi"' },
    ]);
    expect(parseChannelList('101;Crime, Investigation\n102;Two')).toEqual([
      { line: 1, channel: '101', label: 'Crime, Investigation' },
      { line: 2, channel: '102', label: 'Two' },
    ]);
    expect(splitFields(' a , "b,c" ,d', ',')).toEqual(['a', 'b,c', 'd']);
  });

  it('keeps a third field only as a candidate icon, which the Hub must have', () => {
    const [line] = parseChannelList('101,BBC One,HD');
    expect(line!.icon).toBe('HD');
    const hub = ['bbc1.png', 'custom_itv.png'];
    expect(knownIcon('HD', hub)).toBeUndefined();
    expect(knownIcon('bbc1', hub)).toBe('bbc1.png');
    expect(knownIcon('CUSTOM_ITV.PNG', hub)).toBe('custom_itv.png');
    expect(knownIcon(undefined, hub)).toBeUndefined();
  });

  it('reads a list file in UTF-8, UTF-16 and Windows-1252', () => {
    expect(decodeListFile(new TextEncoder().encode('1,Télé'))).toBe('1,Télé');
    // Excel's plain CSV on Windows: é is one byte, 0xE9
    expect(decodeListFile(new Uint8Array([0x31, 0x2c, 0x54, 0xe9, 0x6c, 0xe9]))).toBe('1,Télé');
    const le = new Uint8Array([0xff, 0xfe, ...[...'1,Tö'].flatMap((c) => [c.charCodeAt(0), 0])]);
    expect(decodeListFile(le)).toBe('1,Tö');
    const be = new Uint8Array([0xfe, 0xff, ...[...'2,A'].flatMap((c) => [0, c.charCodeAt(0)])]);
    expect(decodeListFile(be)).toBe('2,A');
  });

  it('reads an M3U title after the first comma outside quotes', () => {
    const m3u = '#EXTM3U\n#EXTINF:-1 tvg-chno="3" tvg-name="A, B",News, Sport and more\nhttp://s/3';
    expect(parseChannelList(m3u)).toEqual([
      { line: 2, channel: '3', label: 'News, Sport and more' },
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

  it('takes each name the Hub has for a digit and for Enter', () => {
    const named = (names: string[]) => names.map((name, id) => ({ name, id: `x${id}` }));
    const plain = channelKeys(named([...'0123456789']));
    expect(plain.digits?.map((command) => command.name)).toEqual([...'0123456789']);
    expect(plain.enter).toBeNull();
    for (const enter of ['NumberEnter', 'Enter', 'Ent', '#']) {
      expect(channelKeys(named([...'0123456789', enter])).enter?.name).toBe(enter);
    }
    // NumberEnter before Enter, whatever the order on the device
    expect(channelKeys(named(['Enter', 'NumberEnter'])).enter?.name).toBe('NumberEnter');
    expect(channelKeys(named([...'012345678'])).digits).toBeNull();
  });

  it('never saves over a command that is no sequence, and says when it replaces another one', () => {
    const steps = channelSteps('5', digitCommands, null);
    const learned: DeviceCommand = { name: 'Channel 5', keyCode: 'F9470P2328S1194' };
    const [taken] = planChannels([{ line: 1, channel: '5', label: 'Five' }], 48, false, [learned]);
    expect(taken!.problem).toBe('name_taken');
    const other: DeviceCommand = {
      name: 'channel 5',
      transport: 'macro',
      macroSteps: [{ type: 'command', command: 'Guide' }],
    };
    const [ok] = planChannels([{ line: 1, channel: '5', label: 'Five' }], 48, false, [other]);
    expect(ok!.problem).toBeNull();
    expect(replacesOtherMacro([other], '5', steps)).toBe(true);
    expect(replacesOtherMacro([{ ...other, macroSteps: steps }], '5', steps)).toBe(false);
    expect(replacesOtherMacro([], '5', steps)).toBe(false);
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
      transport: 'macro',
      icon: 'bbc',
    });
    expect(channelFavorite({ line: 1, channel: '5', label: 'Five' }, 'd1', 'c_9')).toEqual({
      label: 'Five',
      deviceId: 'd1',
      command: 'Channel 5',
      commandId: 'c_9',
      transport: 'macro',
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

  it('compares names by their letters and digits, of any script', () => {
    expect(iconKey('  BBC One  ')).toBe('bbcone');
    expect(iconKey('Arte & Co+')).toBe('arteandcoplus');
    expect(iconKey('Télé Québec')).toBe('telequebec');
    expect(iconKey('Россия 24')).toBe('россия24');
    const numbers = buildIconIndex([
      item('picons', '24', '24'),
      item('tv-logos', 'italy/20', '20', 'italy'),
    ]);
    expect(matchChannelIcon(numbers, 'Россия 24')).toBeNull();
    expect(matchChannelIcon(numbers, 'МИР 24')).toBeNull();
    expect(matchChannelIcon(numbers, 'Наука 2.0')).toBeNull();
  });

  it('takes a full match before one without the quality ending, and brand icons last', () => {
    const oneHd = item('picons', 'bbconehd', 'Bbc One Hd');
    const brand = item('simple-icons', 'bbc-one', 'Bbc One');
    expect(matchChannelIcon(buildIconIndex([ukOne, oneHd, brand]), 'BBC One HD')).toBe(oneHd);
    expect(matchChannelIcon(buildIconIndex([brand, ukOne]), 'BBC One')).toBe(ukOne);
    expect(matchChannelIcon(buildIconIndex([brand, piconOne]), 'BBC One')).toBe(piconOne);
    expect(matchChannelIcon(buildIconIndex([brand]), 'BBC One')).toBe(brand);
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
