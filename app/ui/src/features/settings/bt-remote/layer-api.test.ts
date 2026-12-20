import { describe, expect, it } from 'vitest';
import { curlCommand, layerUrl, restCommandYaml } from './layer-api';

const tv = { hubUrl: 'http://192.168.1.1:8089/', slot: 2, name: 'tv', token: true };
const own = { ...tv, name: '', token: false };

describe('layer calls', () => {
  it('names the slot, on or off and the layer, or no layer for the activity’s own', () => {
    expect(layerUrl(tv, true)).toBe('http://192.168.1.1:8089/api/rf/layer?slot=2&on=1&name=tv');
    expect(layerUrl(own, false)).toBe('http://192.168.1.1:8089/api/rf/layer?slot=2&on=0');
  });

  it('sends the token only when sign-in is on', () => {
    expect(curlCommand(tv, true)).toBe(
      'curl -X POST -H "Authorization: Bearer YOUR_TOKEN" "http://192.168.1.1:8089/api/rf/layer?slot=2&on=1&name=tv"',
    );
    expect(curlCommand(own, true)).toBe(
      'curl -X POST "http://192.168.1.1:8089/api/rf/layer?slot=2&on=1"',
    );
  });

  it('gives Home Assistant an on and an off command, the token in secrets.yaml', () => {
    expect(restCommandYaml({ ...tv, name: 'Sky-menu' })).toBe(
      [
        '# secrets.yaml: harmony_hub_token: "Bearer YOUR_TOKEN"',
        'rest_command:',
        '  harmony_layer_sky_menu_on:',
        '    url: "http://192.168.1.1:8089/api/rf/layer?slot=2&on=1&name=Sky-menu"',
        '    method: post',
        '    headers:',
        '      Authorization: !secret harmony_hub_token',
        '  harmony_layer_sky_menu_off:',
        '    url: "http://192.168.1.1:8089/api/rf/layer?slot=2&on=0&name=Sky-menu"',
        '    method: post',
        '    headers:',
        '      Authorization: !secret harmony_hub_token',
        '# In an automation or a script:',
        '#   action: rest_command.harmony_layer_sky_menu_on',
      ].join('\n'),
    );
    expect(restCommandYaml(own)).not.toContain('Authorization');
    expect(restCommandYaml(own)).toContain('harmony_layer_activity_off:');
  });
});
