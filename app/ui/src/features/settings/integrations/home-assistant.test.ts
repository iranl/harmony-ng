import { describe, expect, it } from 'vitest';
import { actionYaml, moveItem, sendCommandScript, type ActionOptions } from './home-assistant';

const options: ActionOptions = {
  deviceId: '72918237',
  deviceName: 'Samsung TV',
  commands: ['PowerToggle', 'InputHdmi2'],
  delaySecs: 0.4,
  holdSecs: 0,
  repeats: 1,
  indent: false,
  byId: true,
};

describe('actionYaml', () => {
  it('writes the step of the legacy builder, which Home Assistant accepts', () => {
    expect(actionYaml(options)).toBe(
      [
        '- action: script.harmony_send_command',
        '  data:',
        '    device_id: "72918237"  # Samsung TV',
        '    command:',
        '      - PowerToggle',
        '      - InputHdmi2',
        '    delay_secs: 0.4',
        '    hold_secs: 0',
      ].join('\n'),
    );
  });

  it('indents for an automation’s actions, names the device, and adds repeats', () => {
    expect(actionYaml({ ...options, indent: true, byId: false, repeats: 3 })).toBe(
      [
        '      - action: script.harmony_send_command',
        '        data:',
        '          device: "Samsung TV"',
        '          command:',
        '            - PowerToggle',
        '            - InputHdmi2',
        '          delay_secs: 0.4',
        '          hold_secs: 0',
        '          num_repeats: 3',
      ].join('\n'),
    );
  });

  it('quotes what YAML would read as something else than the command name', () => {
    const yaml = actionYaml({
      ...options,
      deviceName: 'TV "Living"\nroom',
      commands: ['1', 'Off', 'Input: HDMI', 'Volume Up', '#5'],
    });
    expect(yaml).toContain('device_id: "72918237"  # TV "Living" room');
    expect(yaml).toContain('- "1"');
    expect(yaml).toContain('- "Off"');
    expect(yaml).toContain('- "Input: HDMI"');
    expect(yaml).toContain('- Volume Up');
    expect(yaml).toContain('- "#5"');
    expect(actionYaml({ ...options, byId: false, deviceName: 'TV "Living"' })).toContain(
      'device: "TV \\"Living\\""',
    );
  });
});

describe('sendCommandScript', () => {
  it('publishes to the Hub’s own base topic', () => {
    const script = sendCommandScript('home/harmony');
    expect(script).toMatch(/^harmony_send_command:\n/);
    expect(script).toContain('topic: "home/harmony/send_command"');
  });
});

describe('moveItem', () => {
  it('swaps with the neighbour, and leaves the ends as they are', () => {
    expect(moveItem(['a', 'b', 'c'], 2, -1)).toEqual(['a', 'c', 'b']);
    expect(moveItem(['a', 'b', 'c'], 0, 1)).toEqual(['b', 'a', 'c']);
    expect(moveItem(['a', 'b'], 0, -1)).toEqual(['a', 'b']);
  });
});
