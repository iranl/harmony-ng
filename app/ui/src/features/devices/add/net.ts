import { formatNumber, t, type MessageKey } from '../../../lib/i18n/index.svelte';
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
export const NET_LIMITS = {
  port: [1, 65535],
  timeoutMs: [500, 15000],
  closeDelayMs: [0, 1000],
  headers: 8,
} as const;

/**
 * The longest texts the Hub keeps, in bytes (config_sanitize.c, `sanitize_net_device` and
 * `sanitize_net_command`): a longer one is stored empty, with no error.
 */
export const NET_MAX_BYTES = {
  user: 128,
  password: 256,
  token: 1024,
  path: 1024,
  body: 2048,
  contentType: 128,
  payload: 2048,
  hexPayload: 6144,
} as const;

/** A field's problem: a message, or a text longer than the Hub keeps. */
export type NetProblem = MessageKey | { readonly maxBytes: number };

export function problemText(problem: NetProblem): string {
  return typeof problem === 'string'
    ? t(problem)
    : t('command_add.net_too_long', { max: formatNumber(problem.maxBytes) });
}

const bytes = (text: string) => new TextEncoder().encode(text).length;

/** The problem of a text over `max` bytes, as an entry to spread into a problem record. */
function tooLong<K extends string>(key: K, text: string, max: number) {
  return bytes(text) > max ? ({ [key]: { maxBytes: max } } as Record<K, NetProblem>) : {};
}
export const NET_TIMEOUT_DEFAULT = 3000;
export const HTTP_METHODS = ['GET', 'POST', 'PUT', 'PATCH', 'DELETE', 'HEAD'] as const;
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

/** The headers the Hub's HTTP client sets itself (config_sanitize.c, `net_header_name_ok`). */
const HUB_HEADERS = ['host', 'connection', 'content-length', 'transfer-encoding'];
/** A header name the Hub keeps: an RFC 9110 token of at most 64 characters. */
const HEADER_NAME = /^[A-Za-z0-9!#$%&'*+.^_`|~-]{1,64}$/;
const HEADER_VALUE_MAX_BYTES = 1024;

/**
 * Why typed headers cannot be saved: a line that is not one, more than the Hub keeps, or one it
 * would leave out (`sanitize_net_headers`, which skips it with no error on a command).
 */
function headersProblem(text: string): MessageKey | null {
  const parsed = parseHeaders(text);
  if ('bad' in parsed) return 'command_add.net_bad_header';
  const { headers } = parsed;
  if (headers.length > NET_LIMITS.headers) return 'command_add.net_too_many_headers';
  if (headers.some(({ name }) => HUB_HEADERS.includes(name.toLowerCase())))
    return 'command_add.net_header_hub';
  if (headers.some(({ name }) => !HEADER_NAME.test(name))) return 'command_add.net_header_name';
  return headers.some(({ value }) => bytes(value) > HEADER_VALUE_MAX_BYTES)
    ? 'command_add.net_header_value_long'
    : null;
}

export interface ConnectionForm {
  host: string;
  /** Empty: the Hub's default (80, or 443 with TLS, for HTTP). A number field gives a number. */
  port: string | number;
  timeoutMs: string | number;
  /** TCP without TLS: how long the connection stays open after a command (0: closed at once). */
  closeDelayMs: string | number;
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
    closeDelayMs: String(connection.tcpCloseDelayMs ?? 0),
    tls: connection.netTls === true,
    tlsCheck: connection.netTlsVerify ?? 'verify',
    headers: headerLines(connection.httpHeaders),
    auth: connection.httpAuthType ?? 'none',
    user: connection.httpUser ?? '',
    password: '',
    token: '',
  };
}

/**
 * The port the Hub uses (http_api_devices.c, `net_effective_port`): the one given, else 443 with
 * TLS, else 80.
 */
function effectivePort(port: string | number | undefined, tls: boolean): number {
  const number = Number(port);
  return Number.isInteger(number) && number > 0 ? number : tls ? 443 : 80;
}

/**
 * Whether a save keeps the stored address (`net_address_changes`): same host (case ignored),
 * port in use and TLS. Another one makes the Hub drop the stored password and token.
 */
export function sameAddress(form: ConnectionForm, stored: NetConnection): boolean {
  const tls = stored.netTls === true;
  return (
    form.host.trim().toLowerCase() === (stored.netHost ?? '').toLowerCase() &&
    form.tls === tls &&
    effectivePort(form.port, form.tls) === effectivePort(stored.netPort, tls)
  );
}

/** What a field of a stored secret says: kept when left empty, or to be typed again. */
export function secretHint(
  form: ConnectionForm,
  stored: NetConnection,
  secret: 'password' | 'token',
): MessageKey | undefined {
  const has = secret === 'password' ? stored.hasHttpPassword : stored.hasHttpToken;
  if (!has) return undefined;
  return sameAddress(form, stored) ? 'command_add.net_secret_kept' : 'command_add.net_secret_again';
}

/** What a number field holds, as typed: it gives a number, or nothing once cleared. */
const typed = (value: string | number | null | undefined) => String(value ?? '').trim();

const inRange = (value: string | number, [low, high]: readonly [number, number]) => {
  const number = typed(value) === '' ? NaN : Number(value);
  return Number.isInteger(number) && number >= low && number <= high;
};

type ConnectionField =
  'host' | 'port' | 'timeoutMs' | 'closeDelayMs' | 'headers' | 'user' | 'password' | 'token';

/** Whether a connection uses the close delay: plain TCP (a TLS one closes at once). */
export const usesCloseDelay = (transport: NetTransport, form: ConnectionForm) =>
  transport === 'tcp' && !form.tls;

/**
 * What is wrong with a connection, field by field; empty when it can be saved. `stored` is the
 * connection as the Hub holds it: a secret it would drop on a new address must be typed again.
 */
export function connectionProblems(
  transport: NetTransport,
  form: ConnectionForm,
  stored: NetConnection = {},
): Partial<Record<ConnectionField, NetProblem>> {
  const headers = transport === 'http' ? headersProblem(form.headers) : null;
  const again = (secret: 'password' | 'token') =>
    form.auth === (secret === 'password' ? 'basic' : 'bearer') &&
    form[secret] === '' &&
    secretHint(form, stored, secret) === 'command_add.net_secret_again';
  return {
    ...(transport === 'http' && credentialProblems(form)),
    ...(transport === 'http' &&
      again('password') && { password: 'command_add.net_secret_required' }),
    ...(transport === 'http' && again('token') && { token: 'command_add.net_secret_required' }),
    ...(form.host.trim() === '' && { host: 'command_add.net_host_required' }),
    // An HTTP device without a port takes 80, or 443 with TLS; a TCP device needs one.
    ...((typed(form.port) !== '' || transport === 'tcp') &&
      !inRange(form.port, NET_LIMITS.port) && { port: 'command_add.net_port_range' }),
    ...(!inRange(form.timeoutMs, NET_LIMITS.timeoutMs) && {
      timeoutMs: 'command_add.net_timeout_range',
    }),
    ...(usesCloseDelay(transport, form) &&
      !inRange(form.closeDelayMs, NET_LIMITS.closeDelayMs) && {
        closeDelayMs: 'command_add.net_close_delay_range',
      }),
    ...(headers && { headers }),
  };
}

/** The credentials of the chosen kind the Hub would store empty: a user with `:`, a long secret. */
function credentialProblems(form: ConnectionForm): Partial<Record<ConnectionField, NetProblem>> {
  if (form.auth === 'bearer') return tooLong('token', form.token, NET_MAX_BYTES.token);
  if (form.auth !== 'basic') return {};
  return {
    ...(form.user.includes(':')
      ? { user: 'command_add.net_user_colon' as const }
      : tooLong('user', form.user.trim(), NET_MAX_BYTES.user)),
    ...tooLong('password', form.password, NET_MAX_BYTES.password),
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
  // With TLS the field is hidden and the stored delay is left as it is (the Hub ignores it).
  if (transport === 'tcp')
    return usesCloseDelay(transport, form)
      ? { ...base, tcpCloseDelayMs: Number(form.closeDelayMs) }
      : base;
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

/** A path as the Hub stores it: with its leading `/`, or `/` alone when empty. */
export function netPath(path: string): string {
  const trimmed = path.trim();
  return trimmed.startsWith('/') ? trimmed : `/${trimmed}`;
}

/**
 * Why the request or payload cannot be saved, by field: what `sanitize_net_command` would store
 * otherwise than typed (a path with a space, a text longer than it keeps).
 */
export function netCommandProblems(
  transport: NetTransport,
  form: NetCommandForm,
): Partial<Record<'path' | 'body' | 'contentType' | 'headers' | 'payload', NetProblem>> {
  if (transport === 'http') {
    const headers = headersProblem(form.headers);
    const path = netPath(form.path);
    return {
      ...(/\s/.test(path)
        ? { path: 'command_add.net_path_space' as const }
        : tooLong('path', path, NET_MAX_BYTES.path)),
      ...tooLong('body', form.body, NET_MAX_BYTES.body),
      ...tooLong('contentType', form.contentType.trim(), NET_MAX_BYTES.contentType),
      ...(headers && { headers }),
    };
  }
  if (form.format === 'text') return tooLong('payload', form.payload, NET_MAX_BYTES.payload);
  if (!isHex(form.payload)) return { payload: 'command_add.net_bad_hex' };
  return tooLong('payload', form.payload, NET_MAX_BYTES.hexPayload);
}

/** The fields of a new HTTP or TCP command; the Hub gives it the code `HTTP:` or `TCP:<name>`. */
export function netCommandFields(transport: NetTransport, form: NetCommandForm): CommandFields {
  const common = { name: form.name.trim(), commandClass: form.commandClass };
  if (transport === 'tcp') return { ...common, tcpPayload: form.payload, tcpFormat: form.format };
  const parsed = parseHeaders(form.headers);
  return {
    ...common,
    httpMethod: form.method,
    httpPath: netPath(form.path),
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
