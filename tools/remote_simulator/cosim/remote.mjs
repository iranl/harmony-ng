import { firmware } from '../firmware.mjs'
import { createConnection } from 'node:net'
import { once } from 'node:events'
import assert from 'node:assert/strict'

const socket = createConnection(process.argv[2])
await once(socket, 'connect')
let sent = false
const remote = await firmware('m2', {}, (e) => {
  if (e.kind !== 'start') return
  assert(!sent)
  sent = true
  console.log('WASM TX', e.report_hex)
  socket.write(Buffer.from(e.report_hex, 'hex'))
})
// Do not advance to the scripted completion until a real daemon result is received.
for (let i = 0; i < 2; i++) {
  remote.touch(0, 120, 64)
  remote.touch(2, 120, 64)
}
assert(sent)
let data = Buffer.alloc(0)
for await (const chunk of socket) {
  data = Buffer.concat([data, chunk])
  if (data.length < 32) continue
  console.log('WASM host RX', data.toString('hex'))
  assert.equal(data[0], 0x20)
  assert.equal(data[5], 0x0a)
  assert.equal(data[7], 49)
  assert.equal(data[8], 0)
  assert.equal(data[31], 0)
  remote.tick(800, 1)
  assert.equal(remote.read().activity, '1')
  assert.equal(remote.read().view, 'commands')
  break
}
assert.equal(data.length, 32)
console.log('PASS daemon-gated switch, modeled remote sync completion')
