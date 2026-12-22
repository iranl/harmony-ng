// Minimal wire client used by the acceptance tests.
import { spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { once } from 'node:events'
import { join } from 'node:path'
import assert from 'node:assert/strict'

export async function client(args = [], version = '2025-11-25') {
  const child = spawn(
    join(import.meta.dirname, 'target/debug/hng-sim-mcp' + (process.platform === 'win32' ? '.exe' : '')),
    args,
    { windowsHide: true, stdio: ['pipe', 'pipe', 'inherit'] },
  )
  const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]()
  const modern = version === '2026-07-28'
  let id = 0
  async function send(method, params = {}) {
    if (modern)
      params._meta = {
        'io.modelcontextprotocol/protocolVersion': version,
        'io.modelcontextprotocol/clientCapabilities': {},
      }
    child.stdin.write(JSON.stringify({ jsonrpc: '2.0', method, id: ++id, params }) + '\n')
    const line = await lines.next()
    assert(!line.done, 'MCP disconnected')
    const reply = JSON.parse(line.value)
    assert.equal(reply.id, id)
    return reply
  }
  if (!modern) {
    const r = await send('initialize', {
      protocolVersion: version,
      capabilities: {},
      clientInfo: { name: 'lab', version: '1' },
    })
    assert.equal(r.result.protocolVersion, version)
    assert.equal(r.result.serverInfo.name, 'hng-sim-mcp')
    child.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
  }
  const request = (op, args = {}) => send('tools/call', { name: 'hng_sim_' + op, arguments: args })
  async function call(op, args = {}) {
    const { result, error } = await request(op, args)
    assert(!error, JSON.stringify(error))
    assert(!result.isError, JSON.stringify(result.structuredContent))
    const data = result.structuredContent
    assert.equal(data.simulated, true)
    if (op === 'capture' || op === 'compare') {
      const image = result.content.find((c) => c.type === 'image')
      assert.equal(image.mimeType, 'image/png')
      data.png = Buffer.from(image.data, 'base64')
    }
    return data
  }
  return {
    call,
    request,
    send,
    async end() {
      const done = once(child, 'exit')
      child.stdin.end()
      const [code] = await done
      assert.equal(code, 0)
    },
  }
}
