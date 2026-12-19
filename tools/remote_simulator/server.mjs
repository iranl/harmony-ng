import { createServer } from 'node:http'
import net from 'node:net'
import { createInterface } from 'node:readline'
import { randomUUID } from 'node:crypto'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { readFileSync } from 'node:fs'
import { Runtime } from './runtime.mjs'

const args = process.argv.slice(2)
const runtime = new Runtime()
const pipe = (id) =>
  process.platform === 'win32' ? '\\\\.\\pipe\\hng-sim-' + id : join(tmpdir(), 'hng-sim-' + id + '.sock')
let queue = Promise.resolve()
function serial(job) {
  const result = queue.then(job)
  queue = result.catch(() => {})
  return result
}
const lines = (input) => createInterface({ input, crlfDelay: Infinity })
async function serve(input, output) {
  const client = randomUUID()
  try {
    for await (const line of lines(input)) {
      const { op, args } = JSON.parse(line)
      const result = await serial(() => runtime.call(client, op, args))
      output.write(JSON.stringify(result) + '\n')
    }
  } finally {
    await serial(() => runtime.disconnect(client))
  }
}
function realtime(clients) {
  return setInterval(
    () =>
      serial(() => {
        for (const s of runtime.homes.values()) {
          // Wait for the first viewer before starting the default shell's idle timer.
          if (s.owner === 'shell' && !clients?.size && s.ms === 0 && !s.rev) continue
          if (s.config.clock_mode === 'realtime' && s.ms <= 86400000 - 28) {
            s.advance({ frames: 1 })
            s.rev++
          }
        }
        if (clients)
          for (const [id, last] of clients)
            if (Date.now() - last > 3000) {
              for (const s of runtime.homes.values()) s.release(id)
              clients.delete(id)
            }
      }),
    28,
  )
}
if (args[0] === '--worker') {
  if (args.length === 1) {
    const timer = realtime()
    try {
      await serve(process.stdin, process.stdout)
    } finally {
      clearInterval(timer)
    }
  } else {
    if (args.length !== 3 || args[1] !== '--attach' || !/^[-0-9a-f]{36}$/.test(args[2]))
      throw Error('Expected --attach <instance UUID>')
    const socket = net.connect(pipe(args[2]))
    socket.pipe(process.stdout)
    process.stdin.pipe(socket)
    socket.on('close', () => process.stdin.destroy())
  }
} else {
  const instance = randomUUID(),
    token = randomUUID()
  const files = new Map([
    ['/', 'index.html'],
    ['/ui.js', 'ui.js'],
    ['/style.css', 'style.css'],
  ])
  const clients = new Map()
  const broker = net.createServer((socket) => {
    socket.on('error', () => socket.destroy())
    serve(socket, socket).catch(() => socket.destroy())
  })
  broker.maxConnections = 8
  broker.listen(pipe(instance))
  const server = createServer(async (req, res) => {
    const reject = () => {
      res.writeHead(403)
      res.end()
    }
    if (req.headers.host !== '127.0.0.1:' + server.address().port) return reject()
    res.setHeader('Cache-Control', 'no-store')
    res.setHeader(
      'Content-Security-Policy',
      "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'; base-uri 'none'",
    )
    if (req.method === 'GET' && files.has(req.url)) {
      res.setHeader(
        'Content-Type',
        { '/': 'text/html', '/ui.js': 'text/javascript', '/style.css': 'text/css' }[req.url] +
          '; charset=utf-8',
      )
      return res.end(readFileSync(join(import.meta.dirname, files.get(req.url))))
    }
    if (
      req.method !== 'POST' ||
      req.url !== '/api' ||
      req.headers.origin !== 'http://' + req.headers.host ||
      req.headers['x-simulator'] !== token ||
      !(Number(req.headers['content-length']) <= 65536)
    )
      return reject()
    try {
      let body = ''
      for await (const chunk of req) body += chunk
      const { client, op, args = {} } = JSON.parse(body)
      if (
        typeof client !== 'string' ||
        !/^[-0-9a-f]{36}$/.test(client) ||
        (!clients.has(client) && clients.size >= 12)
      )
        return reject()
      clients.set(client, Date.now())
      const result = await serial(async () => {
        if (op === 'release') {
          for (const s of runtime.homes.values()) s.release(client)
          return {}
        }
        if (op === 'watch') {
          const sessions = [...runtime.homes.values()]
          const s = runtime.homes.get(args.session_id) ?? sessions[0]
          const state = s?.state()
          const stamp = s && [s.id, s.frame, s.light, s.generation].join('/')
          return {
            state,
            stamp,
            sessions: sessions.map((h) => ({ id: h.id, model: h.config.model })),
            events: s?.log.filter((e) => e.kind !== 'present').slice(-8),
            png: s && stamp !== args.stamp ? s.capture('visible').png : undefined,
          }
        }
        return runtime.call(op === 'start' ? 'shell' : client, 'hng_sim_' + op, args)
      })
      res.setHeader('Content-Type', 'application/json')
      res.end(JSON.stringify(result))
    } catch {
      reject()
    }
  })
  const build_id = args[0] ?? 'm2'
  const initial = await runtime.call('shell', 'hng_sim_start', {
    build_id,
    model: 'Elite',
    clock_mode: 'realtime',
  })
  if (initial.error) throw Error(initial.error)
  server.listen(0, '127.0.0.1', () => {
    console.log('http://127.0.0.1:' + server.address().port + '/#' + token)
    console.log('hng-sim-mcp --attach ' + instance)
  })
  realtime(clients)
}
