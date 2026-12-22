import { matcher } from '../devices';
import type { NewCommand } from './add-command';

/** A key the Hub taps on a Bluetooth host: its command name and its HID usage, or PS3 code. */
export type BtKey = NewCommand;

export type BtKeyGroupId = 'navigation' | 'media' | 'audio' | 'tv' | 'numbers' | 'ps3';

export interface BtKeyGroup {
  readonly id: BtKeyGroupId;
  readonly keys: readonly BtKey[];
}

const key = (name: string, code: string): BtKey => ({ name, code });

/**
 * The standard keys (legacy `BT_STANDARD_KEY_PRESETS`, docs/BLUETOOTH_HID_CODES.md): HID usages
 * of the keyboard (`07`) and consumer (`0C`) pages, and the BD Remote codes a host paired as a
 * PlayStation 3 takes, which `hub_btstack` drops for any other host.
 */
export const BT_KEY_GROUPS: readonly BtKeyGroup[] = [
  {
    id: 'navigation',
    keys: [
      key('Select', 'HID:07:0028'),
      key('DirectionUp', 'HID:07:0052'),
      key('DirectionDown', 'HID:07:0051'),
      key('DirectionLeft', 'HID:07:0050'),
      key('DirectionRight', 'HID:07:004F'),
      key('Back', 'HID:0C:0224'),
      key('Home', 'HID:0C:0223'),
      key('Menu', 'HID:0C:0040'),
      key('Escape', 'HID:07:0029'),
      key('PowerToggle', 'HID:0C:0030'),
      key('Search', 'HID:0C:0221'),
      key('Tab', 'HID:07:002B'),
      key('Space', 'HID:07:002C'),
      key('Backspace', 'HID:07:002A'),
    ],
  },
  {
    id: 'media',
    keys: [
      key('Play', 'HID:0C:00B0'),
      key('Pause', 'HID:0C:00B1'),
      key('PlayPause', 'HID:0C:00CD'),
      key('Stop', 'HID:0C:00B7'),
      key('NextTrack', 'HID:0C:00B5'),
      key('PreviousTrack', 'HID:0C:00B6'),
      key('FastForward', 'HID:0C:00B3'),
      key('Rewind', 'HID:0C:00B4'),
    ],
  },
  {
    id: 'audio',
    keys: [
      key('VolumeUp', 'HID:0C:00E9'),
      key('VolumeDown', 'HID:0C:00EA'),
      key('Mute', 'HID:0C:00E2'),
    ],
  },
  {
    id: 'tv',
    keys: [
      key('ChannelUp', 'HID:0C:009C'),
      key('ChannelDown', 'HID:0C:009D'),
      key('Info', 'HID:0C:008D'),
      key('PageUp', 'HID:07:004B'),
      key('PageDown', 'HID:07:004E'),
      key('ContextMenu', 'HID:07:0065'),
    ],
  },
  {
    id: 'numbers',
    // 1 to 9 are usages 1E to 26, 0 is 27.
    keys: Array.from({ length: 10 }, (_, digit) =>
      key(
        `Number${digit}`,
        `HID:07:00${(digit === 0 ? 0x27 : 0x1d + digit).toString(16).toUpperCase()}`,
      ),
    ),
  },
  {
    id: 'ps3',
    keys: [
      key('PS', 'PS3:43'),
      key('Triangle', 'PS3:5C'),
      key('Circle', 'PS3:5D'),
      key('Cross', 'PS3:5E'),
      key('Square', 'PS3:5F'),
      key('Start', 'PS3:53'),
      key('SelectButton', 'PS3:50'),
      key('L1', 'PS3:5A'),
      key('R1', 'PS3:5B'),
      key('L2', 'PS3:58'),
      key('R2', 'PS3:59'),
      key('TopMenu', 'PS3:1A'),
      key('PopUpMenu', 'PS3:40'),
      key('Eject', 'PS3:16'),
      key('Display', 'PS3:70'),
      key('Subtitle', 'PS3:63'),
      key('Audio', 'PS3:64'),
      key('Angle', 'PS3:65'),
      key('StepBack', 'PS3:60'),
      key('StepForward', 'PS3:61'),
      key('Red', 'PS3:81'),
      key('Green', 'PS3:82'),
      key('Yellow', 'PS3:83'),
      key('Blue', 'PS3:80'),
    ],
  },
];

/** The groups with the keys whose name or code holds the query; a group left empty goes. */
export function filterBtKeys(query: string): BtKeyGroup[] {
  const matches = matcher(query);
  return BT_KEY_GROUPS.map((group) => ({
    ...group,
    keys: group.keys.filter(({ name, code }) => matches(name) || matches(code)),
  })).filter((group) => group.keys.length > 0);
}

/** The keys a custom code starts from (legacy quick suggestions), taken from the catalogue. */
const SUGGESTED = ['Search', 'ContextMenu', 'Info', 'PageUp', 'PageDown', 'PowerToggle'];

export const BT_SUGGESTIONS: readonly BtKey[] = BT_KEY_GROUPS.flatMap(({ keys }) => keys).filter(
  ({ name }) => SUGGESTED.includes(name),
);
