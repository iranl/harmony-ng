/**
 * The calls that turn a shared key layer on and off (`POST /api/rf/layer`, docs/API.md 7.6), to
 * copy into a script or Home Assistant. They are code, so their texts stay in English.
 */
export interface LayerCall {
  /** The Hub's address, as this app reaches it. */
  hubUrl: string;
  /** The RF slot whose layer is shared. */
  slot: number;
  /** The named layer, or '' for the running activity's own. */
  name: string;
  /** Whether a call needs an access token: sign-in is on. */
  token: boolean;
}

/** What the user puts an access token in place of. */
export const TOKEN_PLACEHOLDER = 'YOUR_TOKEN';

export function layerUrl({ hubUrl, slot, name }: LayerCall, on: boolean): string {
  const query = `slot=${slot}&on=${on ? 1 : 0}${name ? `&name=${name}` : ''}`;
  return `${hubUrl.replace(/\/+$/, '')}/api/rf/layer?${query}`;
}

/** One `curl` command, for a shell or a script. */
export function curlCommand(call: LayerCall, on: boolean): string {
  const auth = call.token ? `-H "Authorization: Bearer ${TOKEN_PLACEHOLDER}" ` : '';
  return `curl -X POST ${auth}"${layerUrl(call, on)}"`;
}

/**
 * Two `rest_command`s for Home Assistant's configuration.yaml, on and off, with the token kept in
 * secrets.yaml, and how an automation calls them.
 */
export function restCommandYaml(call: LayerCall): string {
  const id = `harmony_layer_${call.name ? call.name.toLowerCase().replaceAll('-', '_') : 'activity'}`;
  const entry = (on: boolean) => [
    `  ${id}_${on ? 'on' : 'off'}:`,
    `    url: "${layerUrl(call, on)}"`,
    '    method: post',
    ...(call.token ? ['    headers:', '      Authorization: !secret harmony_hub_token'] : []),
  ];
  return [
    ...(call.token ? [`# secrets.yaml: harmony_hub_token: "Bearer ${TOKEN_PLACEHOLDER}"`] : []),
    'rest_command:',
    ...entry(true),
    ...entry(false),
    '# In an automation or a script:',
    `#   action: rest_command.${id}_on`,
  ].join('\n');
}
