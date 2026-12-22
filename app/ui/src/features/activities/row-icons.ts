import downIcon from '@phosphor-icons/core/assets/regular/arrow-down.svg?raw';
import upIcon from '@phosphor-icons/core/assets/regular/arrow-up.svg?raw';
import duplicateIcon from '@phosphor-icons/core/assets/regular/copy.svg?raw';
import menuIcon from '@phosphor-icons/core/assets/regular/dots-three-vertical.svg?raw';
import editIcon from '@phosphor-icons/core/assets/regular/pencil-simple.svg?raw';
import playIcon from '@phosphor-icons/core/assets/regular/play.svg?raw';
import powerIcon from '@phosphor-icons/core/assets/regular/power.svg?raw';
import deleteIcon from '@phosphor-icons/core/assets/regular/trash.svg?raw';
import { remoteIcon } from '../../lib/icons/remote';
import { phosphorPaths } from '../../lib/icons/phosphor';

/** The icons of the activity rows: Start, Turn off, what can be done with a row, and its menu. */
export const ROW_ICONS = {
  buttons: remoteIcon.regular,
  delete: phosphorPaths(deleteIcon),
  down: phosphorPaths(downIcon),
  duplicate: phosphorPaths(duplicateIcon),
  edit: phosphorPaths(editIcon),
  menu: phosphorPaths(menuIcon),
  play: phosphorPaths(playIcon),
  power: phosphorPaths(powerIcon),
  up: phosphorPaths(upIcon),
};
