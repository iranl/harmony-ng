import bluetooth from '@phosphor-icons/core/assets/regular/bluetooth.svg?raw';
import broadcast from '@phosphor-icons/core/assets/regular/broadcast.svg?raw';
import globe from '@phosphor-icons/core/assets/regular/globe.svg?raw';
import plugsConnected from '@phosphor-icons/core/assets/regular/plugs-connected.svg?raw';
import puzzlePiece from '@phosphor-icons/core/assets/regular/puzzle-piece.svg?raw';
import shareNetwork from '@phosphor-icons/core/assets/regular/share-network.svg?raw';
import stack from '@phosphor-icons/core/assets/regular/stack.svg?raw';
import type { MessageKey } from '../../../lib/i18n/index.svelte';
import { phosphorPaths } from '../../../lib/icons/phosphor';
import type { BASIC_KINDS } from './draft';

/** Each basic kind's icon, name and line of help, on the wizard's cards. */
export const KINDS: Record<
  (typeof BASIC_KINDS)[number],
  { paths: readonly string[]; title: MessageKey; help: MessageKey }
> = {
  IR: {
    paths: phosphorPaths(broadcast),
    title: 'device_new.kind_ir',
    help: 'device_new.kind_ir_help',
  },
  BT: {
    paths: phosphorPaths(bluetooth),
    title: 'device_new.kind_bt',
    help: 'device_new.kind_bt_help',
  },
  MQTT: {
    paths: phosphorPaths(shareNetwork),
    title: 'device_new.kind_mqtt',
    help: 'device_new.kind_mqtt_help',
  },
  HTTP: {
    paths: phosphorPaths(globe),
    title: 'device_new.kind_http',
    help: 'device_new.kind_http_help',
  },
  TCP: {
    paths: phosphorPaths(plugsConnected),
    title: 'device_new.kind_tcp',
    help: 'device_new.kind_tcp_help',
  },
  Combined: {
    paths: phosphorPaths(stack),
    title: 'device_new.kind_combined',
    help: 'device_new.kind_combined_help',
  },
};

export const PLUGIN_ICON = phosphorPaths(puzzlePiece);
