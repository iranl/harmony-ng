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

/** Each icon drawn as the app and the remotes draw a device that has it (`deviceIconPaths`). */
export function deviceIconChoices(): IconChoice[] {
  return Object.entries(DEVICE_ICONS).map(([key, name]) => ({
    key,
    label: typeof name === 'string' ? t(name) : name.brand,
    paths: deviceIconPaths({ icon: key, name: '' }),
  }));
}
