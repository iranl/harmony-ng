import activitiesFill from '@phosphor-icons/core/assets/fill/play-circle-fill.svg?raw';
import devicesFill from '@phosphor-icons/core/assets/fill/television-fill.svg?raw';
import settingsFill from '@phosphor-icons/core/assets/fill/gear-six-fill.svg?raw';
import activities from '@phosphor-icons/core/assets/regular/play-circle.svg?raw';
import devices from '@phosphor-icons/core/assets/regular/television.svg?raw';
import settings from '@phosphor-icons/core/assets/regular/gear-six.svg?raw';
import type { TabId } from '../router/routes';
import { phosphorPaths, type IconWeights } from './phosphor';
import { remoteIcon } from './remote';

function weights(regular: string, fill: string): IconWeights {
  return { regular: phosphorPaths(regular), fill: phosphorPaths(fill) };
}

/** The bottom bar's and the rail's icons: fill marks the selected tab (docs/UI_DESIGN.md 14). */
export const tabIcons: Record<TabId, IconWeights> = {
  remote: remoteIcon,
  activities: weights(activities, activitiesFill),
  devices: weights(devices, devicesFill),
  settings: weights(settings, settingsFill),
};
