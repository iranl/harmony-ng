import { createServer } from 'node:http'
import net from 'node:net'
import { createInterface } from 'node:readline'
import { randomUUID } from 'node:crypto'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { Runtime } from './runtime.mjs'
import { catalog, refreshCatalog } from './firmware.mjs'
import { navigateToRoute, ROUTES } from './routes.mjs'
import { applyBookmark, captureBookmark, STARTER_BOOKMARKS } from './bookmarks.mjs'
import { compareLiveBookmark } from './scenario.mjs'
import { captureTransitionStrip, TRANSITION_ACTIONS } from './transitions.mjs'
import { ackAgentInbox, clearAgentInbox, listAgentInbox, submitScreenToAgent } from './agent-inbox.mjs'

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
    ['/', [join(import.meta.dirname, 'index.html'), 'text/html; charset=utf-8']],
    ['/ui.js', [join(import.meta.dirname, 'ui.js'), 'text/javascript; charset=utf-8']],
    ['/style.css', [join(import.meta.dirname, 'style.css'), 'text/css; charset=utf-8']],
  ])
  const photoDir = process.env.SIM_PHOTO_DIR
  const photos = { Elite: false, Ultimate: false }
  if (photoDir && existsSync(photoDir)) {
    const elitePhoto = join(photoDir, 'harmony-elite.png')
    const ultimatePhoto = join(photoDir, 'harmony-ultimate.png')
    if (existsSync(elitePhoto)) {
      files.set('/elite.png', [elitePhoto, 'image/png'])
      photos.Elite = true
    }
    if (existsSync(ultimatePhoto)) {
      files.set('/ultimate.png', [ultimatePhoto, 'image/png'])
      photos.Ultimate = true
    }
  }
  const clients = new Map()
  const probeCache = new Map()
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
      const [filePath, type] = files.get(req.url)
      res.setHeader('Content-Type', type)
      return res.end(readFileSync(filePath))
    }
    if (req.method === 'GET' && (req.url === '/elite.png' || req.url === '/ultimate.png')) {
      res.writeHead(404)
      return res.end()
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
          refreshCatalog()
          const sessions = [...runtime.homes.values()]
          const s = runtime.homes.get(args.session_id) ?? sessions[0]
          const state = s?.state()
          const stamp = s && [s.id, s.frame, s.light, s.generation].join('/')
          return {
            state,
            stamp,
            sessions: runtime.listSessionMeta(),
            builds: [...catalog.values()].map((b) => ({
              id: b.meta.id,
              commit: b.meta.commit,
              themes: b.meta.themes,
            })),
            photos,
            routes: ROUTES,
            starters: STARTER_BOOKMARKS,
            transition_actions: TRANSITION_ACTIONS,
            inbox_pending: listAgentInbox({ pendingOnly: true }).length,
            events: s?.log.filter((e) => e.kind !== 'present').slice(-8),
            png: s && stamp !== args.stamp ? s.capture('visible').png : undefined,
          }
        }
        if (op === 'probe') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          const stamp = [s.id, s.frame, s.light, s.generation].join('/')
          const qx = Number.isInteger(args.x) ? args.x : -1
          const qy = Number.isInteger(args.y) ? args.y : -1
          let cached = probeCache.get(s.id)
          if (!cached || cached.stamp !== stamp) {
            const full = s.probe(-1, -1)
            cached = { stamp, data: full }
            probeCache.set(s.id, cached)
          }
          const out = { ...cached.data }
          if (qx >= 0 && qx < 240 && qy >= 0 && qy < 320) {
            const px = s.f.raw().readUInt16LE((qy * 240 + qx) * 2)
            const r8 = ((px >> 11) << 3) | (px >> 13)
            const g8 = (((px >> 5) & 63) << 2) | ((px >> 9) & 3)
            const b8 = ((px & 31) << 3) | ((px & 31) >> 2)
            const hex = '#' + [r8, g8, b8].map((v) => v.toString(16).padStart(2, '0')).join('').toUpperCase()
            const hit = (out.regions ?? []).find((r) => qx >= r.x && qx < r.x + r.w && qy >= r.y && qy < r.y + r.h)
            out.point = {
              x: qx,
              y: qy,
              rgb565: '0x' + px.toString(16).padStart(4, '0').toUpperCase(),
              hex,
              kind: hit?.kind ?? null,
              index: hit?.index ?? -1,
              label: hit?.label ?? '',
              dispatch: !out.screen_on ? 'wake_only' : out.locked ? 'locked' : (hit?.dispatch ?? 'none'),
            }
          }
          return out
        }
        if (op === 'route') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          const next = await navigateToRoute(s, args.route, args.arg ?? null, client)
          probeCache.delete(s.id)
          return next
        }
        if (op === 'bookmark_capture') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          return { bookmark: captureBookmark(s, args.name ?? '') }
        }
        if (op === 'bookmark_apply') {
          const targetId = args.new_session ? null : args.session_id
          const res = await applyBookmark(runtime, args.new_session ? 'shell' : client, targetId, args.bookmark, args.build_id ?? null)
          if (res.state?.session_id) probeCache.delete(res.state.session_id)
          return res
        }
        if (op === 'compare_live') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          const bm = args.bookmark ?? captureBookmark(s, 'live-compare')
          const otherBuild = args.other_build_id || s.config.build_id
          if (!catalog.has(otherBuild)) refreshCatalog()
          if (!catalog.has(otherBuild)) return { error: 'missing_build' }
          return await compareLiveBookmark(runtime, applyBookmark, bm, s.config.build_id, otherBuild)
        }
        if (op === 'transition_strip') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          const bm = captureBookmark(s, 'transition')
          return await captureTransitionStrip(runtime, bm, args.action || 'swipe_left', { buildId: s.config.build_id })
        }
        if (op === 'prune_sessions') {
          return runtime.pruneSessions({ ownerOnly: !!args.owner_only, client })
        }
        if (op === 'pin_session') {
          return { ok: runtime.pinSession(args.session_id, args.pinned !== false) }
        }
        if (op === 'submit_agent') {
          const s = runtime.homes.get(args.session_id)
          if (!s) return { error: 'missing_session' }
          const sub = submitScreenToAgent(s, {
            note: String(args.note ?? '').slice(0, 500),
            selection: args.selection ?? null,
            includeOverlay: !!args.include_overlay,
          })
          return { ...sub, pending_count: listAgentInbox({ pendingOnly: true }).length }
        }
        if (op === 'agent_inbox') {
          const act = args.action ?? 'list'
          if (act === 'ack') return ackAgentInbox({ id: args.id ?? 'all' })
          if (act === 'clear') return clearAgentInbox()
          const items = listAgentInbox({ pendingOnly: !!args.pending_only })
          return { items, pending_count: items.filter((x) => x.status === 'pending').length }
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
  runtime.pinSession(initial.session_id, true, 'primary')
  const port = Number(process.env.SIM_PORT) || 0
  server.listen(port, '127.0.0.1', () => {
    const actualPort = server.address().port
    try {
      const buildsDir = join(import.meta.dirname, 'builds')
      mkdirSync(buildsDir, { recursive: true })
      writeFileSync(
        join(buildsDir, 'server.json'),
        JSON.stringify({ port: actualPort, instance, pid: process.pid }, null, 2),
        { mode: 0o600 },
      )
    } catch {}
    console.log('http://127.0.0.1:' + actualPort + '/#' + token)
    console.log('hng-sim-mcp --attach ' + instance)
  })
  realtime(clients)
}
