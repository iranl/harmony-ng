import { t, type MessageKey } from '../../lib/i18n/index.svelte';
import { ICON_KEYWORDS, type IconKeyword } from '../../lib/icons/item-icons';

/**
 * The icons of the legacy activity editor (`#actEditIcon` in android-app/index.html), stored as
 * `<keyword>.png`: one per remote keyword, and Custom, which the remotes draw from the name.
 */
export const ICON_CHOICES: readonly string[] = [
  ...ICON_KEYWORDS.map((keyword) => `${keyword}.png`),
  'generic.png',
];

/** The name of each choice. Brand names are names, not translated. */
const NAMES: Record<IconKeyword | 'generic', MessageKey | { brand: string }> = {
  watchtv: 'activity_icons.watch_tv',
  movie: 'activity_icons.movie',
  music: 'activity_icons.music',
  game: 'activity_icons.game',
  ps: { brand: 'PlayStation' },
  xbox: { brand: 'Xbox' },
  switch: { brand: 'Nintendo Switch' },
  shield: { brand: 'NVIDIA Shield' },
  apple: { brand: 'Apple TV' },
  roku: { brand: 'Roku' },
  firetv: { brand: 'Fire TV' },
  pc: 'activity_icons.pc',
  smarttv: 'activity_icons.smart_tv',
  sonos: { brand: 'Sonos' },
  receiver: 'activity_icons.receiver',
  light: 'activity_icons.lights',
  power: 'activity_icons.power_off',
  projector: 'activity_icons.projector',
  bluray: 'activity_icons.bluray',
  satellite: 'activity_icons.satellite',
  soundbar: 'activity_icons.soundbar',
  hifi: 'activity_icons.hifi',
  netflix: { brand: 'Netflix' },
  night: 'activity_icons.night',
  fireplace: 'activity_icons.fireplace',
  sunrise: 'activity_icons.morning',
  fan: 'activity_icons.fan',
  generic: 'activity_icons.custom',
};

/** The choice a stored icon is, with or without `.png`; none for any other value. */
export function iconChoice(icon: string): string | undefined {
  const key = icon.toLowerCase();
  const file = key.endsWith('.png') ? key : `${key}.png`;
  return ICON_CHOICES.includes(file) ? file : undefined;
}

/** The name of a stored icon: its choice's name, else the stored value itself. */
export function activityIconName(icon: string): string {
  const choice = iconChoice(icon);
  if (!choice) return icon;
  const name = NAMES[choice.slice(0, -'.png'.length) as IconKeyword | 'generic'];
  return typeof name === 'string' ? t(name) : name.brand;
}
