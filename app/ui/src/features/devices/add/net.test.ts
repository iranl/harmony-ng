import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import {
  connectionForm,
  connectionProblems,
  connectionSave,
  deviceConnection,
  netCommandFields,
  netCommandForm,
  netCommandProblems,
  netPath,
  NET_MAX_BYTES,
  parseHeaders,
  problemText,
  sameAddress,
  secretHint,
  testSummary,
} from './net';

const tv: Device = {
  id: '50',
  name: 'TV',
  type: 'HTTP',
  netHost: 'tv.lan',
  netTls: true,
  netTlsVerify: 'pin',
  httpHeaders: [{ name: 'X-Key', value: 'abc' }],
  httpAuthType: 'bearer',
  hasHttpToken: true,
  commands: [],
};

describe('HTTP and TCP creators', () => {
  it('reads the device’s own connection, or a combined device’s object', () => {
    expect(deviceConnection(tv, 'http')).toBe(tv);
    const den: Device = { ...tv, type: 'Combined', tcp: { netHost: 'avr.lan', netPort: 23 } };
    expect(deviceConnection(den, 'tcp')).toEqual({ netHost: 'avr.lan', netPort: 23 });
    expect(deviceConnection(den, 'http')).toEqual({});
  });

  it('opens a connection with the Hub’s defaults and no secret', () => {
    expect(connectionForm(tv)).toEqual({
      host: 'tv.lan',
      port: '',
      timeoutMs: '3000',
      closeDelayMs: '0',
      tls: true,
      tlsCheck: 'pin',
      headers: 'X-Key: abc',
      auth: 'bearer',
      user: '',
      password: '',
      token: '',
    });
  });

  it('reads headers one per line, and names a line that is not one', () => {
    expect(parseHeaders(' SOAPACTION: "urn:x#Play" \n\nX-A:b:c')).toEqual({
      headers: [
        { name: 'SOAPACTION', value: '"urn:x#Play"' },
        { name: 'X-A', value: 'b:c' },
      ],
    });
    expect(parseHeaders('X-A: b\n: nameless')).toEqual({ bad: ': nameless' });
  });

  it('checks the host, the port (needed for TCP), the timeout and the headers', () => {
    const form = { ...connectionForm(tv), host: ' ', port: '70000', timeoutMs: '100' };
    expect(connectionProblems('http', form)).toEqual({
      host: 'command_add.net_host_required',
      port: 'command_add.net_port_range',
      timeoutMs: 'command_add.net_timeout_range',
    });
    expect(connectionProblems('http', connectionForm(tv))).toEqual({});
    expect(connectionProblems('tcp', connectionForm(tv))).toEqual({
      port: 'command_add.net_port_range',
    });
    const headers = Array.from({ length: 9 }, (_, n) => `X-${n}: v`).join('\n');
    expect(connectionProblems('http', { ...connectionForm(tv), headers })).toEqual({
      headers: 'command_add.net_too_many_headers',
    });
    expect(
      connectionProblems('tcp', { ...connectionForm(tv), port: '23', headers: 'bad' }),
    ).toEqual({});
  });

  it('keeps the address while host (case aside), port in use and TLS stay', () => {
    const form = connectionForm(tv);
    expect(sameAddress(form, tv)).toBe(true);
    expect(sameAddress({ ...form, host: ' TV.lan ' }, tv)).toBe(true);
    // Without a port, a TLS device uses 443, another 80.
    expect(sameAddress({ ...form, port: 443 }, tv)).toBe(true);
    expect(sameAddress({ ...form, port: '8443' }, tv)).toBe(false);
    expect(sameAddress({ ...form, tls: false }, tv)).toBe(false);
    expect(sameAddress({ ...form, tls: false, port: '' }, { ...tv, netTls: false })).toBe(true);
    expect(sameAddress({ ...form, host: 'tv2.lan' }, tv)).toBe(false);
    expect(
      sameAddress({ ...form, tls: false, port: 80 }, { ...tv, netTls: false, netPort: 80 }),
    ).toBe(true);
  });

  it('says a stored secret is kept on the same address, and to type it again on another', () => {
    const form = connectionForm(tv);
    expect(secretHint(form, tv, 'token')).toBe('command_add.net_secret_kept');
    expect(secretHint({ ...form, port: '8443' }, tv, 'token')).toBe('command_add.net_secret_again');
    expect(secretHint(form, tv, 'password')).toBeUndefined();
    expect(secretHint(form, { ...tv, hasHttpPassword: true }, 'password')).toBe(
      'command_add.net_secret_kept',
    );
  });

  it('asks again for a secret a new address drops, and checks what the Hub would empty', () => {
    const moved = { ...connectionForm(tv), host: 'tv2.lan' };
    expect(connectionProblems('http', moved, tv)).toEqual({
      token: 'command_add.net_secret_required',
    });
    expect(connectionProblems('http', { ...moved, token: 'new' }, tv)).toEqual({});
    // Another authentication leaves the stored token to the Hub, which drops it anyway.
    expect(connectionProblems('http', { ...moved, auth: 'none' }, tv)).toEqual({});
    expect(connectionProblems('tcp', { ...moved, port: '23' }, tv)).toEqual({});
    const basic = { ...connectionForm(tv), auth: 'basic' as const };
    expect(
      connectionProblems('http', { ...basic, user: 'a:b', password: 'x'.repeat(257) }),
    ).toEqual({
      user: 'command_add.net_user_colon',
      password: { maxBytes: NET_MAX_BYTES.password },
    });
    expect(connectionProblems('http', { ...basic, password: 'é'.repeat(128) })).toEqual({});
    expect(connectionProblems('http', { ...basic, password: 'é'.repeat(129) })).toEqual({
      password: { maxBytes: 256 },
    });
    expect(connectionProblems('http', { ...connectionForm(tv), token: 'x'.repeat(1025) })).toEqual({
      token: { maxBytes: 1024 },
    });
    expect(problemText({ maxBytes: 1024 })).toBe(
      'At most 1,024 bytes: the Hub stores a longer text empty.',
    );
    expect(problemText('command_add.net_user_colon')).toBe(
      'No colon in a user name: the Hub would store it empty.',
    );
  });

  it('sends the secret of the chosen authentication only, when typed', () => {
    const form = { ...connectionForm(tv), port: '8443', token: '' };
    expect(connectionSave('http', form)).toEqual({
      netHost: 'tv.lan',
      netPort: 8443,
      netTls: true,
      netTlsVerify: 'pin',
      netTimeoutMs: 3000,
      httpHeaders: [{ name: 'X-Key', value: 'abc' }],
      httpAuthType: 'bearer',
      httpUser: '',
    });
    expect(connectionSave('http', { ...form, token: 't0k', password: 'pw' })).toMatchObject({
      httpToken: 't0k',
    });
    expect(connectionSave('http', { ...form, token: 't0k', password: 'pw' })).not.toHaveProperty(
      'httpPassword',
    );
    expect(
      connectionSave('http', { ...form, auth: 'basic', user: ' me ', password: 'pw' }),
    ).toMatchObject({ httpAuthType: 'basic', httpUser: 'me', httpPassword: 'pw' });
    expect(connectionSave('tcp', { ...form, port: '' })).toEqual({
      netHost: 'tv.lan',
      netPort: 0,
      netTls: true,
      netTlsVerify: 'pin',
      netTimeoutMs: 3000,
    });
  });

  it('sends a plain TCP close delay, and keeps the stored one with TLS', () => {
    const receiver: Device = {
      id: '60',
      name: 'Receiver',
      type: 'TCP',
      netHost: 'avr.lan',
      netPort: 33335,
      tcpCloseDelayMs: 500,
      commands: [],
    };
    const form = connectionForm(receiver);
    expect(form.closeDelayMs).toBe('500');
    expect(connectionForm({ ...receiver, tcpCloseDelayMs: undefined }).closeDelayMs).toBe('0');
    expect(connectionSave('tcp', form)).toMatchObject({ tcpCloseDelayMs: 500 });
    expect(connectionSave('tcp', { ...form, closeDelayMs: '0' })).toMatchObject({
      tcpCloseDelayMs: 0,
    });
    // TLS: the field is hidden, nothing is sent, and the Hub keeps what it has
    expect(connectionSave('tcp', { ...form, tls: true })).not.toHaveProperty('tcpCloseDelayMs');
    expect(connectionSave('http', { ...form, auth: 'none' })).not.toHaveProperty('tcpCloseDelayMs');

    expect(connectionProblems('tcp', form)).toEqual({});
    for (const bad of ['1001', '-1', '2.5', ''])
      expect(connectionProblems('tcp', { ...form, closeDelayMs: bad })).toEqual({
        closeDelayMs: 'command_add.net_close_delay_range',
      });
    expect(connectionProblems('tcp', { ...form, closeDelayMs: '1001', tls: true })).toEqual({});
    expect(connectionProblems('http', { ...form, closeDelayMs: '1001', auth: 'none' })).toEqual({});
  });

  it('makes the fields of an HTTP request or a TCP payload', () => {
    const form = { ...netCommandForm(), name: ' Play ', method: 'POST' as const, body: '{}' };
    expect(netCommandFields('http', { ...form, headers: 'SOAPACTION: x' })).toEqual({
      name: 'Play',
      commandClass: 'auto',
      httpMethod: 'POST',
      httpPath: '/',
      httpBody: '{}',
      httpContentType: '',
      httpHeaders: [{ name: 'SOAPACTION', value: 'x' }],
    });
    expect(
      netCommandFields('tcp', { ...form, payload: 'PWON\\r', commandClass: 'fire_once' }),
    ).toEqual({
      name: 'Play',
      commandClass: 'fire_once',
      tcpPayload: 'PWON\\r',
      tcpFormat: 'text',
    });
  });

  it('refuses a header the Hub would leave out of the request', () => {
    const headers = (text: string) =>
      netCommandProblems('http', { ...netCommandForm(), headers: text }).headers;
    expect(headers('SOAPACTION: "urn:x#Play"\nX-Api_Key.v2: ~a')).toBeUndefined();
    expect(headers('host: tv.lan')).toBe('command_add.net_header_hub');
    expect(headers('Transfer-Encoding: chunked')).toBe('command_add.net_header_hub');
    expect(headers('SOAP ACTION: x')).toBe('command_add.net_header_name');
    expect(headers(`${'X'.repeat(64)}: v`)).toBeUndefined();
    expect(headers(`${'X'.repeat(65)}: v`)).toBe('command_add.net_header_name');
    expect(headers(`X-A: ${'é'.repeat(512)}`)).toBeUndefined();
    expect(headers(`X-A: ${'é'.repeat(513)}`)).toBe('command_add.net_header_value_long');
    // A device's headers follow the same rules.
    expect(
      connectionProblems('http', { ...connectionForm(tv), headers: 'Connection: close' }),
    ).toEqual({ headers: 'command_add.net_header_hub' });
  });

  it('refuses a user name over 128 bytes, which the Hub would store empty', () => {
    const basic = { ...connectionForm(tv), auth: 'basic' as const };
    expect(connectionProblems('http', { ...basic, user: 'u'.repeat(128) })).toEqual({});
    expect(connectionProblems('http', { ...basic, user: ` ${'u'.repeat(129)} ` })).toEqual({
      user: { maxBytes: 128 },
    });
  });

  it('puts the leading slash on a path, and refuses what the Hub would store as `/`', () => {
    expect(netPath(' api/lights ')).toBe('/api/lights');
    expect(netPath('/x')).toBe('/x');
    expect(netPath('')).toBe('/');
    expect(netCommandFields('http', { ...netCommandForm(), path: 'api?on=1' })).toMatchObject({
      httpPath: '/api?on=1',
    });
    const http = (fields: Partial<ReturnType<typeof netCommandForm>>) =>
      netCommandProblems('http', { ...netCommandForm(), ...fields });
    expect(http({ path: 'api/lights?on=1 2' })).toEqual({ path: 'command_add.net_path_space' });
    expect(http({ path: `/${'a'.repeat(1023)}` })).toEqual({});
    expect(http({ path: `/${'a'.repeat(1024)}` })).toEqual({ path: { maxBytes: 1024 } });
    expect(http({ body: 'b'.repeat(2049), contentType: 'c'.repeat(129) })).toEqual({
      body: { maxBytes: 2048 },
      contentType: { maxBytes: 128 },
    });
    expect(http({ body: 'b'.repeat(2048), contentType: ` ${'c'.repeat(128)} ` })).toEqual({});
    const tcp = (fields: Partial<ReturnType<typeof netCommandForm>>) =>
      netCommandProblems('tcp', { ...netCommandForm(), ...fields });
    expect(tcp({ payload: 'p'.repeat(2049) })).toEqual({ payload: { maxBytes: 2048 } });
    expect(tcp({ format: 'hex', payload: '0A '.repeat(2048) })).toEqual({});
    expect(tcp({ format: 'hex', payload: '0A '.repeat(2049) })).toEqual({
      payload: { maxBytes: 6144 },
    });
  });

  it('takes hex bytes in pairs, spaces and colons aside', () => {
    const hex = (payload: string) =>
      netCommandProblems('tcp', { ...netCommandForm(), format: 'hex', payload });
    expect(hex('0A:1b 2C')).toEqual({});
    expect(hex('ABC')).toEqual({ payload: 'command_add.net_bad_hex' });
    expect(hex('')).toEqual({ payload: 'command_add.net_bad_hex' });
    expect(netCommandProblems('tcp', { ...netCommandForm(), payload: 'zz' })).toEqual({});
    expect(netCommandProblems('http', { ...netCommandForm(), headers: 'oops' })).toEqual({
      headers: 'command_add.net_bad_header',
    });
  });

  it('sums up a run: outcome, status, error, key and the start of the answer', () => {
    expect(testSummary({ ok: true, status: 200, response: '{"done":true}' })).toBe(
      'Test passed. · HTTP 200 · {"done":true}',
    );
    expect(
      testSummary({ ok: true, pinned: true, tlsFingerprint: '9f86d081884c7d659a2feaa0c55ad015' }),
    ).toBe('Test passed. · key pinned · key 9f86d081884c7d65…');
    expect(testSummary({ ok: false, error: 'certificate rejected' })).toBe(
      'Test failed. · certificate rejected',
    );
    expect(testSummary({ ok: true, response: 'x'.repeat(300) })).toHaveLength(
      'Test passed. · '.length + 120,
    );
  });
});
