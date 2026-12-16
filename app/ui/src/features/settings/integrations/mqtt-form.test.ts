import { describe, expect, it } from 'vitest';
import { mqttStatusResponseFixture } from '../../../test/fixtures/mqttStatus';
import { mqttChanges, mqttErrors, mqttForm, mqttStatusOf } from './mqtt-form';

const saved = mqttForm(mqttStatusResponseFixture.config);

describe('mqttForm', () => {
  it('fills what a first configuration lacks with the Hub’s defaults', () => {
    expect(mqttForm(undefined)).toEqual({
      enabled: false,
      host: '',
      port: 1883,
      username: '',
      password: '',
      baseTopic: 'harmony/hub',
      clientId: '',
      discoveryPrefix: 'homeassistant',
      haDiscovery: true,
    });
  });
});

describe('mqttStatusOf', () => {
  it('reads the switches from the stored settings, where the Hub answers them', () => {
    const config = { ...mqttStatusResponseFixture.config, enabled: true, haDiscovery: false };
    expect(mqttStatusOf({ ...mqttStatusResponseFixture, connected: false, config })).toEqual(
      expect.objectContaining({ connected: false, enabled: true, haDiscovery: false }),
    );
    expect(mqttStatusOf({ ...mqttStatusResponseFixture, config: undefined })).toEqual(
      expect.objectContaining({ enabled: false, haDiscovery: true }),
    );
  });
});

describe('mqttChanges', () => {
  it('sends only what differs, trimmed, and nothing for an untouched form', () => {
    expect(mqttChanges({ ...saved }, saved)).toEqual({});
    expect(
      mqttChanges({ ...saved, host: ' broker.lan ', port: 8883, haDiscovery: false }, saved),
    ).toEqual({ host: 'broker.lan', port: 8883, haDiscovery: false });
  });

  it('sends a typed password only: an empty one keeps the stored secret', () => {
    expect(mqttChanges({ ...saved, password: 's3cret' }, saved)).toEqual({ password: 's3cret' });
    expect(mqttChanges({ ...saved, password: '' }, saved)).not.toHaveProperty('password');
  });

  it('sends an emptied user name, which removes the password, but never an empty client id', () => {
    expect(mqttChanges({ ...saved, username: '' }, saved)).toEqual({ username: '' });
    expect(mqttChanges({ ...saved, clientId: '' }, saved)).toEqual({});
  });
});

describe('mqttErrors', () => {
  it('accepts the stored settings', () => {
    expect(mqttErrors(saved)).toEqual({});
  });

  it('refuses what the Hub would ignore, cut or not connect with', () => {
    expect(mqttErrors({ ...saved, host: '' }).host).toBe('mqtt.error_host_empty');
    expect(mqttErrors({ ...saved, host: '', enabled: false })).toEqual({});
    expect(mqttErrors({ ...saved, host: 'my broker' }).host).toBe('mqtt.error_host');
    expect(mqttErrors({ ...saved, port: 0 }).port).toBe('mqtt.error_port');
    expect(mqttErrors({ ...saved, port: 1.5 }).port).toBe('mqtt.error_port');
    expect(mqttErrors({ ...saved, baseTopic: 'harmony/#' }).baseTopic).toBe('mqtt.error_topic');
    expect(mqttErrors({ ...saved, baseTopic: 'harmony//hub' }).baseTopic).toBe('mqtt.error_topic');
    expect(mqttErrors({ ...saved, baseTopic: '' }).baseTopic).toBe('mqtt.error_topic');
    expect(mqttErrors({ ...saved, discoveryPrefix: 'home assistant' }).discoveryPrefix).toBe(
      'mqtt.error_topic',
    );
    expect(mqttErrors({ ...saved, clientId: 'two words' }).clientId).toBe('mqtt.error_client_id');
  });
});
