import { t, type MessageKey } from '../../../lib/i18n/index.svelte';
import type { CommandFields } from '../../../lib/services/commands';
import type { NetTestResult, NetTransport } from '../../../lib/services/net-devices';
import type {
  CommandClass,
  Device,
  HttpHeader,
  NetConnection,
  NetConnectionSave,
} from '../../../lib/services/types';

/** The Hub's bounds (docs/API.md 3.9). */
export const NET_LIMITS = { port: [1, 65535], timeoutMs: [500, 15000], headers: 8 } as const;
export const NET_TIMEOUT_DEFAULT = 3000;
export const HTTP_METHODS = ['GET', 'POST', 'PUT', 'PATCH', 'DELETE'] as const;
export const TLS_CHECKS = ['verify', 'pin', 'insecure'] as const;
export const HTTP_AUTHS = ['none', 'basic', 'bearer'] as const;

type TlsCheck = (typeof TLS_CHECKS)[number];
type HttpAuth = (typeof HTTP_AUTHS)[number];

/** The connection a creator works on: the device's own, or a combined device's object (3.10). */
export function deviceConnection(device: Device, transport: NetTransport): NetConnection {
  return device.type === 'Combined' ? (device[transport] ?? {}) : device;
}

/** Headers as the form shows them: one `Name: value` per line. */
export function headerLines(headers: readonly HttpHeader[] = []): string {
  return headers.map(({ name, value }) => `${name}: ${value}`).join('\n');
}

/** Headers typed one per line, or the first line that is not `Name: value`. */
export function parseHeaders(text: string): { headers: HttpHeader[] } | { bad: string } {
  const headers: HttpHeader[] = [];
  for (const line of text.split('\n').map((each) => each.trim())) {
    if (line === '') continue;
    const colon = line.indexOf(':');
    if (colon <= 0) return { bad: line };
    headers.push({ name: line.slice(0, colon).trim(), value: line.slice(colon + 1).trim() });
  }
  return { headers };
}

/** Why typed headers cannot be saved: a line that is not one, or more than the Hub keeps. */
function headersProblem(text: string): MessageKey | null {
  const parsed = parseHeaders(text);
  if ('bad' in parsed) return 'command_add.net_bad_header';
  return parsed.headers.length > NET_LIMITS.headers ? 'command_add.net_too_many_headers' : null;
}

export interface ConnectionForm {
  host: string;
  /** Empty: the Hub's default (80, or 443 with TLS, for HTTP). A number field gives a number. */
  port: string | number;
  timeoutMs: string | number;
  tls: boolean;
  tlsCheck: TlsCheck;
  headers: string;
  auth: HttpAuth;
  user: string;
  /** Empty: the stored password or token is kept. */
  password: string;
  token: string;
}

export function connectionForm(connection: NetConnection): ConnectionForm {
  return {
    host: connection.netHost ?? '',
    port: connection.netPort ? String(connection.netPort) : '',
    timeoutMs: String(connection.netTimeoutMs || NET_TIMEOUT_DEFAULT),
    tls: connection.netTls === true,
    tlsCheck: connection.netTlsVerify ?? 'verify',
    headers: headerLines(connection.httpHeaders),
    auth: connection.httpAuthType ?? 'none',
    user: connection.httpUser ?? '',
    password: '',
    token: '',
  };
}

/** What a number field holds, as typed: it gives a number, or nothing once cleared. */
const typed = (value: string | number | null | undefined) => String(value ?? '').trim();

const inRange = (value: string | number, [low, high]: readonly [number, number]) => {
  const number = typed(value) === '' ? NaN : Number(value);
  return Number.isInteger(number) && number >= low && number <= high;
};

/** What is wrong with a connection, field by field; empty when it can be saved. */
export function connectionProblems(
  transport: NetTransport,
  form: ConnectionForm,
): Partial<Record<'host' | 'port' | 'timeoutMs' | 'headers', MessageKey>> {
  const headers = transport === 'http' ? headersProblem(form.headers) : null;
  return {
    ...(form.host.trim() === '' && { host: 'command_add.net_host_required' }),
    // An HTTP device without a port takes 80, or 443 with TLS; a TCP device needs one.
    ...((typed(form.port) !== '' || transport === 'tcp') &&
      !inRange(form.port, NET_LIMITS.port) && { port: 'command_add.net_port_range' }),
    ...(!inRange(form.timeoutMs, NET_LIMITS.timeoutMs) && {
      timeoutMs: 'command_add.net_timeout_range',
    }),
    ...(headers && { headers }),
  };
}

/** What a save sends; an HTTP connection's headers and credentials, the secrets only when typed. */
export function connectionSave(transport: NetTransport, form: ConnectionForm): NetConnectionSave {
  const base: NetConnectionSave = {
    netHost: form.host.trim(),
    netPort: Number(form.port) || 0,
    netTls: form.tls,
    netTlsVerify: form.tlsCheck,
    netTimeoutMs: Number(form.timeoutMs),
  };
  if (transport === 'tcp') return base;
  const parsed = parseHeaders(form.headers);
  return {
    ...base,
    httpHeaders: 'headers' in parsed ? parsed.headers : [],
    httpAuthType: form.auth,
    httpUser: form.auth === 'basic' ? form.user.trim() : '',
    ...(form.auth === 'basic' && form.password !== '' && { httpPassword: form.password }),
    ...(form.auth === 'bearer' && form.token !== '' && { httpToken: form.token }),
  };
}

export interface NetCommandForm {
  name: string;
  method: (typeof HTTP_METHODS)[number];
  path: string;
  body: string;
  contentType: string;
  headers: string;
  payload: string;
  format: 'text' | 'hex';
  commandClass: CommandClass;
}

export function netCommandForm(): NetCommandForm {
  return {
    name: '',
    method: 'GET',
    path: '',
    body: '',
    contentType: '',
    headers: '',
    payload: '',
    format: 'text',
    commandClass: 'auto',
  };
}

/** Hex bytes as the Hub reads them: pairs of digits, spaces and `:` between them ignored. */
function isHex(text: string): boolean {
  return /^(?:[0-9a-f]{2})+$/i.test(text.replace(/[\s:]/g, ''));
}

/** Why the request or payload cannot be saved, by field. */
export function netCommandProblems(
  transport: NetTransport,
  form: NetCommandForm,
): Partial<Record<'headers' | 'payload', MessageKey>> {
  if (transport === 'http') {
    const headers = headersProblem(form.headers);
    return headers ? { headers } : {};
  }
  return form.format === 'hex' && !isHex(form.payload)
    ? { payload: 'command_add.net_bad_hex' }
    : {};
}

/** The fields of a new HTTP or TCP command; the Hub gives it the code `HTTP:` or `TCP:<name>`. */
export function netCommandFields(transport: NetTransport, form: NetCommandForm): CommandFields {
  const common = { name: form.name.trim(), commandClass: form.commandClass };
  if (transport === 'tcp') return { ...common, tcpPayload: form.payload, tcpFormat: form.format };
  const parsed = parseHeaders(form.headers);
  return {
    ...common,
    httpMethod: form.method,
    httpPath: form.path.trim() || '/',
    httpBody: form.body,
    httpContentType: form.contentType.trim(),
    httpHeaders: 'headers' in parsed ? parsed.headers : [],
  };
}

/** What a test run said, for the status line: its HTTP status, error, key and answer. */
export function testSummary(result: NetTestResult): string {
  const { status, error, pinned, tlsFingerprint, response } = result;
  const parts = [
    ...(status ? [`HTTP ${status}`] : []),
    ...(error ? [error] : []),
    ...(pinned ? [t('command_add.net_pinned')] : []),
    ...(tlsFingerprint
      ? [t('command_add.net_fingerprint', { fingerprint: tlsFingerprint.slice(0, 16) })]
      : []),
    ...(response ? [response.slice(0, 120)] : []),
  ];
  const outcome = t(result.ok ? 'command_add.net_test_ok' : 'command_add.net_test_failed');
  return [outcome, ...parts].join(' · ');
}
