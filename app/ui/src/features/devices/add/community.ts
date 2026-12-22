import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { CommunitySource } from '../../../lib/services/community-ir';
import type { IrCodeKind, IrFileCommand, IrProblem } from '../../../lib/services/ir-files';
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

const PROBLEMS: Readonly<Record<IrProblem, MessageKey>> = {
  protocol: 'command_add.import_why_protocol',
  malformed: 'command_add.import_why_malformed',
  long: 'command_add.import_why_long',
  same: 'command_add.import_why_same',
};

/**
 * A file's command as the import list shows it: the file's protocol, and what its code is or why
 * it has none.
 */
export function communityCode(entry: IrFileCommand): ImportCode {
  const { name, code, kind, protocol, problem, sameAs = '' } = entry;
  const parts = [protocol, kind === 'unsupported' ? undefined : t(KIND_LABELS[kind])];
  return {
    name,
    code,
    detail: parts.filter(Boolean).join(' · '),
    ...(problem && { problem: t(PROBLEMS[problem], { command: sameAs }) }),
  };
}
