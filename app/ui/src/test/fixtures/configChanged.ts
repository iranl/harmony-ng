import type { ConfigChangedEvent } from '../../lib/services/types';

/** `config_changed`, docs/API.md 10.10: one event can name several files. */
export const configChangedFixture = {
  type: 'config_changed',
  seq: 19,
  ts: 1762387200,
  files: ['devices'],
} satisfies ConfigChangedEvent;

export const configChangedMultipleFixture = {
  type: 'config_changed',
  seq: 20,
  ts: 1762387210,
  files: ['activities', 'settings', 'remote_map'],
} satisfies ConfigChangedEvent;
