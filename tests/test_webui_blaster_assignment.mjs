import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const html = readFileSync(new URL('../android-app/index.html', import.meta.url), 'utf8');
const deviceAssignment = html.slice(html.indexOf('id="curDevPortSelect"'), html.indexOf('</select>', html.indexOf('id="curDevPortSelect"')));
const commandAssignment = html.slice(html.indexOf('id="editCmdPort"'), html.indexOf('</select>', html.indexOf('id="editCmdPort"')));
const frontend = readFileSync(new URL('../frontend/src/views/setup/devices-studio.js', import.meta.url), 'utf8');

function optionValue(source, key) {
  const option = source.match(new RegExp(`<option value="(\\d+)" data-i18n="${key}"`));
  assert.ok(option, `missing assignment option ${key}`);
  return Number(option[1]);
}

assert.deepEqual({
  hub: optionValue(deviceAssignment, 'hub_internal_ir_only'),
  port1: optionValue(deviceAssignment, 'precision_blaster_1'),
  port2: optionValue(deviceAssignment, 'precision_blaster_2'),
  hubAndPort1: optionValue(deviceAssignment, 'hub_plus_blaster_1'),
  hubAndPort2: optionValue(deviceAssignment, 'hub_plus_blaster_2'),
  bothPorts: optionValue(deviceAssignment, 'blaster_1_plus_2'),
}, { hub: 1, port1: 2, port2: 4, hubAndPort1: 3, hubAndPort2: 5, bothPorts: 6 });

assert.deepEqual({
  hub: optionValue(commandAssignment, 'opt_hub_internal_only'),
  port1: optionValue(commandAssignment, 'opt_precision_blaster_1'),
  port2: optionValue(commandAssignment, 'opt_precision_blaster_2'),
}, { hub: 1, port1: 2, port2: 4 });

assert.match(frontend, /value: 1, text: t\('ir_port_internal'/);
assert.match(frontend, /value: 2, text: t\('ir_port_blaster1'/);
assert.match(frontend, /value: 4, text: t\('ir_port_blaster2'/);

console.log('Blaster assignment masks match the hardware emitter bits.');
