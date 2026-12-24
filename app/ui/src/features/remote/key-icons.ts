import backIcon from '@phosphor-icons/core/assets/regular/arrow-u-up-left.svg?raw';
import downIcon from '@phosphor-icons/core/assets/regular/caret-down.svg?raw';
import leftIcon from '@phosphor-icons/core/assets/regular/caret-left.svg?raw';
import rightIcon from '@phosphor-icons/core/assets/regular/caret-right.svg?raw';
import upIcon from '@phosphor-icons/core/assets/regular/caret-up.svg?raw';
import forwardIcon from '@phosphor-icons/core/assets/regular/fast-forward.svg?raw';
import homeIcon from '@phosphor-icons/core/assets/regular/house.svg?raw';
import menuIcon from '@phosphor-icons/core/assets/regular/list.svg?raw';
import pauseIcon from '@phosphor-icons/core/assets/regular/pause.svg?raw';
import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
import rewindIcon from '@phosphor-icons/core/assets/regular/rewind.svg?raw';
import louderIcon from '@phosphor-icons/core/assets/regular/speaker-high.svg?raw';
import quieterIcon from '@phosphor-icons/core/assets/regular/speaker-low.svg?raw';
import muteIcon from '@phosphor-icons/core/assets/regular/speaker-slash.svg?raw';
import exitIcon from '@phosphor-icons/core/assets/regular/x.svg?raw';
import { phosphorPaths } from '../../lib/icons/phosphor';
import type { KeyRole, RemoteKey } from './keys';

const ICONS: Partial<Record<KeyRole, readonly string[]>> = {
  up: phosphorPaths(upIcon),
  down: phosphorPaths(downIcon),
  left: phosphorPaths(leftIcon),
  right: phosphorPaths(rightIcon),
  volumeUp: phosphorPaths(louderIcon),
  volumeDown: phosphorPaths(quieterIcon),
  mute: phosphorPaths(muteIcon),
  rewind: phosphorPaths(rewindIcon),
  play: phosphorPaths(playIcon),
  pause: phosphorPaths(pauseIcon),
  fastForward: phosphorPaths(forwardIcon),
  back: phosphorPaths(backIcon),
  home: phosphorPaths(homeIcon),
  menu: phosphorPaths(menuIcon),
  exit: phosphorPaths(exitIcon),
};

/** The icon of a key of the app's, unless it has a caption to show. */
export const keyIcon = ({
  role,
  captioned,
}: Pick<RemoteKey, 'role' | 'captioned'>): readonly string[] | undefined =>
  role && !captioned ? ICONS[role] : undefined;
