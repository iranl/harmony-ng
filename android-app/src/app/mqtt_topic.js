/* The topic the Hub publishes a command of an MQTT device on (docs/API.md 8.1), worked out as
 * mqtt_dispatch_button_pulse_topic() in payload/source/hub_mqtt.c does. */
const DEFAULT_TEMPLATE = '{base_topic}/button/{device}/{command}';
const BASE = ['{base_topic}', '{baseTopic}', '{base}', '{root}'];
const DEVICE = ['{device_id}', '{deviceId}', '{device}', '{deviceName}'];
const COMMAND = ['{command}', '{button}'];

/* The first spelling the topic holds, replaced once, as the Hub's replace_token() */
function replaceToken(topic, names, value) {
  const name = names.find(n => topic.includes(n));
  return name === undefined ? topic : topic.replace(name, () => value);
}

/* Every spelling of the device stands for its name (its id without one), as on the Hub */
export function mqttCommandTopic(dev, baseTopic, command) {
  let topic = dev?.mqttTopic || DEFAULT_TEMPLATE;
  if (BASE.some(n => topic.includes(n))) topic = replaceToken(topic, BASE, baseTopic);
  else if (topic.startsWith('/')) topic = baseTopic + topic;
  topic = replaceToken(topic, DEVICE, String(dev?.name || dev?.id || 'device'));
  return replaceToken(topic, COMMAND, command);
}
