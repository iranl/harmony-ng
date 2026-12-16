import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { CommunitySource } from '../../../lib/services/community-ir';
import type { IrCodeKind, IrFileCommand } from '../../../lib/services/ir-files';
import type { ImportCode } from './add-command';

/** The databases by their projects' names, which are not translated. */
export const SOURCE_NAMES: Readonly<Record<CommunitySource, string>> = {
  flipper: 'Flipper-IRDB',
  irdb: 'probonopd/irdb',
  lirc: 'LIRC (lirc-remotes)',
  smartir: 'SmartIR',
};

const KIND_LABELS: Readonly<Record<Exclude<IrCodeKind, 'unsupported'>, MessageKey>> = {
  keycode: 'command_add.community_kind_keycode',
  raw: 'command_add.community_kind_raw',
  pronto: 'command_add.community_kind_pronto',
  broadlink: 'command_add.community_kind_broadlink',
};

/** A file's command as the import list shows it: the file's protocol, and what its code is. */
export function communityCode({ name, code, kind, protocol }: IrFileCommand): ImportCode {
  const parts = [protocol, kind === 'unsupported' ? undefined : t(KIND_LABELS[kind])];
  return { name, code, detail: parts.filter(Boolean).join(' · ') };
}
