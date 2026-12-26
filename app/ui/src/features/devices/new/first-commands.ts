import clipboard from '@phosphor-icons/core/assets/regular/clipboard-text.svg?raw';
import database from '@phosphor-icons/core/assets/regular/database.svg?raw';
import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import { phosphorPaths } from '../../../lib/icons/phosphor';
import type { Device } from '../../../lib/services/types';
import { addCommandPath, creatableChoices, type IrView } from '../add/add-command';
import type { ChoiceTransport } from '../devices';
import { KINDS, PLUGIN_ICON } from './kinds';

/** A way to give a new device its first commands: where it is done, and what its card says. */
export interface CommandsCard {
  readonly path: string;
  readonly title: string;
  readonly help: string;
  readonly icon: readonly string[];
}

const IR_CARDS: readonly {
  view: IrView;
  title: MessageKey;
  help: MessageKey;
  icon: readonly string[];
}[] = [
  {
    view: 'learn',
    title: 'device_new.commands_learn',
    help: 'device_new.commands_learn_help',
    icon: KINDS.IR.paths,
  },
  {
    view: 'archive',
    title: 'device_new.commands_search',
    help: 'device_new.commands_search_help',
    icon: phosphorPaths(database),
  },
  {
    view: 'paste',
    title: 'device_new.commands_paste',
    help: 'device_new.commands_paste_help',
    icon: phosphorPaths(clipboard),
  },
];

/** The other transports have one add screen each. */
const CARDS: Partial<Record<ChoiceTransport, { help: MessageKey; icon: readonly string[] }>> = {
  bt: { help: KINDS.BT.help, icon: KINDS.BT.paths },
  mqtt: { help: KINDS.MQTT.help, icon: KINDS.MQTT.paths },
  http: { help: 'device_new.commands_net_help', icon: KINDS.HTTP.paths },
  tcp: { help: 'device_new.commands_net_help', icon: KINDS.TCP.paths },
  plugin: { help: 'device_new.commands_plugin_help', icon: PLUGIN_ICON },
};

/** The cards of the wizard's Commands step: the ways to add commands to the device, in its order. */
export function commandsCards(device: Device): CommandsCard[] {
  return creatableChoices(device).flatMap((choice) => {
    if (choice.transport === 'ir') {
      return IR_CARDS.map(({ view, title, help, icon }) => ({
        path: addCommandPath(device.id, choice, view),
        title: t(title),
        help: t(help),
        icon,
      }));
    }
    const card = CARDS[choice.transport];
    if (!card) return [];
    return {
      path: addCommandPath(device.id, choice),
      title: t('device_new.commands_add', { transport: choice.label }),
      help: t(card.help),
      icon: card.icon,
    };
  });
}
