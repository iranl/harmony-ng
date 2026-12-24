import type { IconChoice } from '../../lib/components/IconChoiceGrid.svelte';
import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { storedIconName } from '../../lib/icons/icon-name.svelte';
import { deviceIconPaths } from '../../lib/icons/item-icons';

/**
 * The 23 icons of the legacy device wizard (`#newDeviceIcon` in android-app/index.html), stored
 * as these keys. Brand names are names, not translated. The full picker (`IconPicker`) shows them
 * first.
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

/** How the app and the remotes draw a device that has this stored icon (`deviceIconPaths`). */
export function drawDeviceIcon(icon: string): readonly string[] {
  return deviceIconPaths({ icon, name: '' });
}

/** Each of the legacy wizard's icons, drawn as the app draws a device that has it. */
export function deviceIconChoices(): IconChoice[] {
  return Object.keys(DEVICE_ICONS).map((key) => ({
    key,
    label: iconName(key),
    paths: drawDeviceIcon(key),
  }));
}

/** The name of a stored icon; another one (an uploaded or a stock file) as the picker names it. */
export function deviceIconName(icon: string): string {
  return Object.hasOwn(DEVICE_ICONS, icon) ? iconName(icon) : storedIconName(icon);
}
