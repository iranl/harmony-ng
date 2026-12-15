import type { IconChoice } from '../../lib/components/IconChoiceGrid.svelte';
import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { deviceIconPaths } from '../../lib/icons/item-icons';

/**
 * The 23 icons of the legacy device wizard (`#newDeviceIcon` in android-app/index.html), stored
 * as these keys. Brand names are names, not translated. The full picker of the Hub's icon library
 * is lot 17's.
 */
const DEVICE_ICONS: Readonly<Record<string, MessageKey | { brand: string }>> = {
  tv: 'device_icons.tv',
  receiver: 'device_icons.receiver',
  soundbar: 'device_icons.soundbar',
  cable: 'device_icons.cable',
  streamer: 'device_icons.streamer',
  ps: { brand: 'Sony PlayStation' },
  xbox: { brand: 'Microsoft Xbox' },
  switch: { brand: 'Nintendo Switch' },
  shield: { brand: 'NVIDIA Shield' },
  apple: { brand: 'Apple TV' },
  firetv: { brand: 'Amazon Fire TV' },
  roku: { brand: 'Roku' },
  pc: 'device_icons.pc',
  bluray: 'device_icons.bluray',
  projector: 'device_icons.projector',
  sonos: { brand: 'Sonos' },
  heos: { brand: 'Denon HEOS' },
  light: 'device_icons.light',
  plug: 'device_icons.plug',
  blinds: 'device_icons.blinds',
  thermostat: 'device_icons.thermostat',
  fan: 'device_icons.fan',
  generic: 'device_icons.generic',
};

const iconName = (key: string): string => {
  const name = DEVICE_ICONS[key];
  return typeof name === 'string' ? t(name) : name.brand;
};

/**
 * Each icon drawn as the app and the remotes draw a device that has it (`deviceIconPaths`). A
 * stored icon the list lacks (one set by another client) stays first, as "Current icon".
 */
export function deviceIconChoices(current = ''): IconChoice[] {
  const unlisted = current && !Object.hasOwn(DEVICE_ICONS, current) ? [current] : [];
  return [...unlisted, ...Object.keys(DEVICE_ICONS)].map((key) => ({
    key,
    label: Object.hasOwn(DEVICE_ICONS, key) ? iconName(key) : t('activity_icons.current'),
    paths: deviceIconPaths({ icon: key, name: '' }),
  }));
}

/** The name of a stored icon, or the stored value when the list lacks it. */
export function deviceIconName(icon: string): string {
  return Object.hasOwn(DEVICE_ICONS, icon) ? iconName(icon) : icon;
}
