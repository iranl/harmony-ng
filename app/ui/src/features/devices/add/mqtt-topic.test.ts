import { describe, expect, it } from 'vitest';
import type { Device } from '../../../lib/services/types';
import { mqttPulseMs, mqttTopic } from './mqtt-topic';

const plug: Device = { id: '3', name: 'Living Plug', type: 'MQTT', commands: [] };

describe('MQTT topic', () => {
  it('fills the default template with the base topic and the device’s name as it is', () => {
    expect(mqttTopic(plug, 'harmony/hub', 'PowerToggle')).toBe(
      'harmony/hub/button/Living Plug/PowerToggle',
    );
    expect(mqttTopic({ ...plug, name: '' }, 'h', 'On')).toBe('h/button/3/On');
  });

  it('reads any spelling of a placeholder, the first one found, once', () => {
    const topic = (mqttTopic_: string) =>
      mqttTopic({ ...plug, mqttTopic: mqttTopic_ }, 'base', 'Play');
    expect(topic('{baseTopic}/{deviceId}/{button}')).toBe('base/Living Plug/Play');
    expect(topic('{root}/{device_id}/{command}/{command}')).toBe('base/Living Plug/Play/{command}');
  });

  it('puts the base topic before a template that starts with /, and nowhere else', () => {
    expect(mqttTopic({ ...plug, mqttTopic: '/plugs/{device}' }, 'base', 'On')).toBe(
      'base/plugs/Living Plug',
    );
    expect(mqttTopic({ ...plug, mqttTopic: 'zigbee2mqtt/{command}' }, 'base', 'On')).toBe(
      'zigbee2mqtt/On',
    );
  });

  it('pulses for the device’s time, or one second', () => {
    expect(mqttPulseMs(plug)).toBe(1000);
    expect(mqttPulseMs({ ...plug, mqttPulseMs: 250 })).toBe(250);
    expect(mqttPulseMs({ ...plug, mqttPulseMs: 0 })).toBe(1000);
    expect(mqttPulseMs({ ...plug, mqttPulseMs: -5 })).toBe(1000);
  });
});
