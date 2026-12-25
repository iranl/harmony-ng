import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
import { remoteIcon } from '../../lib/icons/remote';
import { phosphorPaths } from '../../lib/icons/phosphor';

/** The icons of the activity rows: Start, Turn off and the remote's buttons. */
export const ROW_ICONS = {
  buttons: remoteIcon.regular,
  play: phosphorPaths(playIcon),
  power: phosphorPaths(powerIcon),
};
