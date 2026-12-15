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
  parseHeaders,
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
