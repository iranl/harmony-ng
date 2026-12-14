import type { HubHttpClient } from './http';
import type { MqttSaveRequest, MqttStatusResponse } from './types';

type MqttHttp = Pick<HubHttpClient, 'get' | 'post'>;

/** The broker connection and the stored settings, without the password (docs/API.md 8.1). */
export function getMqttStatus(http: MqttHttp): Promise<MqttStatusResponse> {
  return http.get<MqttStatusResponse>('/api/mqtt-status');
}

/** The client reconnects with the new settings; their state comes back as `mqtt_status`. */
export function saveMqtt(http: MqttHttp, request: MqttSaveRequest): Promise<unknown> {
  return http.post('/api/mqtt-save', request);
}

/**
 * Asks the Hub to publish its Home Assistant discovery entities and retained state again. The Hub
 * does that on `<base>/sync`, which it subscribes to: it publishes there itself and the broker
 * hands the message back (docs/API.md 1.10 `mqtt_publish`, 8.1). The answer is `ok` even when
 * MQTT is off, so the caller checks the connection first.
 */
export function requestRediscovery(http: MqttHttp, baseTopic: string): Promise<unknown> {
  return http.post('/api/system-action', {
    action: 'mqtt_publish',
    topic: `${baseTopic}/sync`,
    payload: 'PRESS',
  });
}
