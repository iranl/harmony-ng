// Usage: node test.mjs [output directory] [build ID]
import { client } from './client.mjs'
import { Runtime } from './runtime.mjs'
import assert from 'node:assert/strict'
import { sha } from './frame.mjs'
import { tools } from './schema.mjs'
import { hash } from './digest.mjs'
import { createRequire } from 'node:module'
import fs from 'node:fs'
import { join } from 'node:path'
const out = process.argv[2],
  build_id = process.argv[3] ?? 'm2'
if (out) fs.mkdirSync(out, { recursive: true })
const originalBuild = hash(import.meta.dirname, ['builds/' + build_id])
const save = (name, data) => {
  if (out) fs.writeFileSync(join(out, name), data)
}
const json = (data) => JSON.stringify(data, null, 2)
assert.equal(
  sha(JSON.stringify(tools)),
  'c83fee4aa03ce1dd76f3c198f19b71cf07f21b15a55bbeddc1d92d3daa6d2ffa',
  'Review schema changes before updating v1',
)
save('tools.json', json(tools))
const tap = (x, y) => ({ type: 'tap', x, y }),
  key = (key) => ({ type: 'key', key })
const swipe = { type: 'swipe', x: 190, y: 150, to_x: 80, to_y: 150, duration_ms: 128 }
const config = {
  build_id,
  model: 'Elite',
  fixture: 'five',
  seed: 20261217,
  clock_mode: 'manual',
  options: { font: 'large', confirm: true },
}
for (const version of ['2024-11-05', '2025-03-26', '2025-06-18', '2025-11-25', '2026-07-28']) {
  const m = await client([], version)
  try {
    const actual = (await m.send('tools/list')).result.tools
    assert.deepEqual(
      actual.map((t) => t.name),
      tools.map((t) => t.name),
    )
    for (const [i, t] of actual.entries()) assert.deepEqual(t.inputSchema, tools[i].inputSchema)
    assert.equal((await m.call('sessions')).sessions.length, 0)
    console.log('PASS', version, actual.length, 'tools')
  } finally {
    await m.end()
  }
}
const { call, request, send, end } = await client()
async function trace(model, pages) {
  const start = await call('start', { ...config, model, options: { ...config.options, pages } })
  const { session_id } = start
  const animated = pages || start.build.flags.includes('-DSIM_TRACK_SWIPE')
  const grouped = start.build.flags.some((arg) => arg.endsWith('/remote_layouts.c'))
  const checkpoints = [],
    steps = []
  const op = async (k, a = {}) => {
    steps.push({ op: k, args: a })
    return call(k, { session_id, ...a })
  }
  const input = (events) => op('input', { events })
  const advance = (ms) => op('advance', { ms })
  const snap = async (name) => {
    const { png, session_id, ...meta } = await op('capture')
    assert.equal(sha(png), meta.sha256)
    assert.equal(png.readUInt32BE(16), 240)
    assert.equal(png.readUInt32BE(20), 320)
    if (pages && model === 'Elite') save(name + '.png', png)
    checkpoints.push({ name, ...meta })
    return meta.raw_sha256
  }
  const original = await snap('home')
  assert.equal(original, (await op('capture')).raw_sha256)
  assert.equal((await op('state')).ms, 0)
  let s = await input(tap(120, 64))
  assert.equal(s.confirm, 0)
  assert.equal(s.accepted[0].target, 0)
  assert.equal(s.emitted.length, 0)
  assert.notEqual(await snap('confirm'), original)
  s = await input(tap(120, 64))
  assert.equal(s.emitted.filter((e) => e.kind === 'start').length, 1)
  await snap('switch')
  // A 4.1.1 activity can still be arriving 900 ms after the second tap.
  s = await op('advance', { until: 'idle', budget_ms: 2000 })
  assert.equal(s.transition, 0)
  assert.equal(s.activity, '1')
  assert.equal(s.view, 'commands')
  assert.equal(s.equipment['101'].input, 'Media Player')
  assert(s.equipment['103'].power)
  const commands = await snap('commands')
  s = await input(swipe)
  assert.equal(s.view, 'numpad')
  assert.equal(s.transition, +animated)
  assert.equal(s.accepted.length, 10)
  const first = await snap('swipe')
  for (let i = 0; i < 3; i++) await op('advance', { frames: 1 })
  const middle = await snap('mid')
  assert.equal(middle !== first, animated)
  s = await input(key('Back'))
  assert.equal(s.view, 'commands')
  assert.equal(s.transition, +animated)
  await snap('interrupted')
  await advance(300)
  assert.equal(await snap('returned'), commands)
  await input(swipe)
  await advance(300)
  await snap('numpad')
  await input(key(model === 'Elite' ? 'Devices' : 'Home'))
  await advance(300)
  await snap('devices')
  await input(tap(120, 61))
  s = await advance(300)
  assert.equal(s.device, 0)
  await snap('denon')
  // On a flat list the device heading doubles as Back. A grouped
  // browser instead has a non-interactive group label below the heading.
  const flatBack = !grouped && start.build.flags.includes('-DSIM_PAGE_DRAG')
  s = await input(tap(120, grouped ? 82 : 54))
  assert.equal(s.emitted.length, 0)
  if (flatBack) {
    assert.equal(s.device, -1)
    await advance(300)
    await input(tap(120, 61))
    assert.equal((await advance(300)).device, 0)
  }
  s = await input({ type: 'swipe', x: 120, y: 240, to_x: 120, to_y: 68, duration_ms: 600 })
  assert.equal(s.emitted.length, 0)
  s = await advance(1500)
  assert(s.scroll_px > 0)
  await snap('scrolled')
  // Use the scrolled row's native fixture coordinate.
  s = await input(tap(120, (grouped ? 462 : flatBack ? 489 : 429) - s.scroll_px))
  assert.deepEqual(
    s.emitted.map((e) => [e.kind, e.id, e.index, e.label]),
    [['device', '101', 8, 'Input Media Player']],
  )
  assert.equal(s.equipment['101'].input, 'Media Player')
  await advance(30000)
  s = await input(tap(120, 250))
  assert(s.accepted[0].suppress)
  assert.deepEqual(
    s.emitted.map((e) => e.kind),
    ['light'],
  )
  s = await op('advance', { until: 'asleep' })
  assert.equal(s.light, 0)
  const visible = await op('capture', { surface: 'visible' })
  assert.notEqual(visible.sha256, (await op('capture')).sha256)
  s = await input(key('VolumeUp'))
  assert.equal(s.light, 1)
  // The key that wakes the panel acts too, and its report goes out before the light.
  assert.equal(s.equipment['101'].volume, 21)
  const woke = s.emitted.map((e) => e.kind)
  assert(woke.includes('button') && woke.indexOf('button') < woke.indexOf('light'))
  const events = []
  let cursor = 0
  while (cursor < s.cursor) {
    const page = await op('events', { cursor })
    assert.equal(page.dropped, 0)
    events.push(...page.events)
    assert(page.next > cursor)
    cursor = page.next
  }
  assert.equal(events.filter((e) => e.kind === 'start').length, 1)
  assert.equal(events[events.findLastIndex((e) => e.kind === 'light') - 1].kind, 'present')
  const { session_id: _, ...state } = s
  const closed = await op('close')
  assert.deepEqual([closed.keys, closed.held_rf, closed.contact], [0, 0, null])
  assert((await op('close')).closed)
  return { model, pages, steps, checkpoints, events, state }
}
try {
  const catalog = await call('catalog')
  assert(catalog.builds.find((b) => b.id === build_id))
  save('catalog.json', json(catalog))
  for (const model of ['Elite', 'Ultimate']) {
    for (const pages of [true, false]) {
      const a = await trace(model, pages)
      const b = await trace(model, pages)
      assert.deepEqual(a, b)
      save(model + (pages ? '-flip' : '-copy') + '.json', json(a))
      console.log(
        'PASS deterministic trace',
        model,
        pages,
        a.checkpoints.length,
        'checkpoints',
        a.events.length,
        'events',
      )
    }
  }
  const a = await call('start', config),
    b = await call('start', { ...config, model: 'Ultimate' })
  const session_id = a.session_id
  const op = (k, args = {}) => call(k, { session_id, ...args })
  const scenario_id = 'apple-v1'
  const replay = await op('replay', { scenario_id })
  assert.deepEqual(replay, await op('replay', { scenario_id }))
  const same = await op('compare', { scenario_id, other_build_id: build_id })
  assert(
    same.checkpoints.every((c) => !c.changed_pixels && !c.state_fields.length && !c.first_event_difference),
  )
  const { png, ...different } = await op('compare', {
    scenario_id,
    other_build_id: build_id,
    other_model: 'Ultimate',
    other_options: { theme: 'light' },
  })
  assert(different.checkpoints[0].changed_pixels > 0)
  assert.equal(png.readUInt32BE(16), 720)
  save('compare.png', png)
  save('compare.json', json(different))
  if (process.argv[4]) {
    const { png, ...result } = await op('compare', { scenario_id, other_build_id: process.argv[4] })
    save('build-comparison.json', json(result))
    console.log(
      'Compared',
      build_id,
      process.argv[4],
      result.checkpoints.map((c) => c.changed_pixels),
    )
  }
  console.log('PASS repeated replay and comparison, native diff rectangle', different.checkpoints[0].rect)
  const failure = async (k, args, err) => {
    const r = await request(k, { session_id, ...args })
    if (err) assert.equal(r.result.structuredContent.error, err)
    else assert.equal(r.error.code, -32602)
  }
  await failure('advance', { ms: 1, frames: 1 })
  await failure('advance', { ms: 300, budget_ms: 100 }, 'budget_exceeded')
  await failure('input', { events: [tap(100, 60), tap(240, 65)] })
  await failure('input', { events: [tap(120, 64), key('Home')] }, 'unsupported_control')
  await failure('input', { events: tap(10, 10), expected_revision: 4 }, 'stale_revision')
  await failure('inject', { change: { url: 'https://invalid.invalid' } })
  await failure('capture', { surface: 'handset' })
  assert((await send('tools/call', { name: 'harmony_hubs', arguments: {} })).error)
  assert.equal((await op('state')).revision, 0)
  await op('input', { events: { type: 'key_down', key: 'VolumeUp' } })
  const held = await op('advance', { ms: 650 })
  assert.equal(held.equipment['101'].volume, 23)
  assert.equal((await call('state', { session_id: b.session_id })).equipment['101'].volume, 20)
  await op('reset')
  await op('inject', { change: { input: 'HDMI 2', receiver: '101' } })
  await op('inject', { change: { miss_next: true } })
  const missed = await op('input', { events: key('VolumeUp') })
  assert.equal(missed.equipment['101'].input, 'HDMI 2')
  assert.equal(missed.equipment['101'].volume, 20)
  assert(missed.emitted.some((e) => e.kind === 'missed'))
  await op('reset')
  if (a.build.rf_reports) {
    await op('inject', { change: { latency_ms: 350 } })
    await op('input', { events: [tap(120, 64), tap(120, 64)] })
    assert.equal((await op('advance', { ms: 349 })).switching, 1)
    assert.equal((await op('advance', { ms: 1 })).activity, '1')
    const start = (await op('events', { kinds: ['start'] })).events[0]
    assert.match(start.report_hex, /^2021120151150031[0-9a-f]{48}$/)
    await op('reset')
    console.log('PASS firmware report bytes and scheduled switch')
  }
  const press = (...keys) => op('input', { events: keys.map(key) })
  const reports = (s) => s.emitted.filter((e) => e.report_hex)
  // The firmware takes the press only: its release can still go out.
  const presses = (s) => reports(s).filter((e) => e.value === 1).length
  // Keys are dropped during a switch. The release of a key held from before still goes out.
  await op('input', { events: { type: 'key_down', key: 'VolumeUp' } })
  let k = await op('input', { events: [tap(120, 64), tap(120, 64), key('Mute')] })
  assert.equal(k.switching, 1)
  assert.equal(k.equipment['101'].mute, false)
  assert.equal(reports(k).filter((e) => e.kind === 'button').length, 0)
  k = await op('input', { events: { type: 'key_up', key: 'VolumeUp' } })
  assert.deepEqual(
    reports(k).map((e) => [e.kind, e.value]),
    [['button', 0]],
  )
  await op('reset')
  // The open menu takes the D-pad, OK and Back. Volume still acts.
  const menu = async () => {
    await op('input', { events: { type: 'key_down', key: 'Activities' } })
    await op('advance', { ms: 1500 })
    const s = await op('input', { events: { type: 'key_up', key: 'Activities' } })
    assert.equal(s.view, 'menu')
  }
  await op('input', { events: [tap(120, 64), tap(120, 64)] }) // Help and Settings need an activity
  await op('advance', { until: 'idle', budget_ms: 2000 })
  await menu()
  const opened = (await op('capture')).raw_sha256
  k = await press('Down')
  assert.deepEqual([k.view, presses(k)], ['menu', 0])
  assert.notEqual((await op('capture')).raw_sha256, opened)
  k = await press('VolumeUp')
  assert.equal(k.equipment['101'].volume, 21)
  k = await press('BackRF')
  assert.equal(k.view, 'commands')
  assert.equal(presses(k), 0)
  await menu()
  k = await press('Down', 'OK')
  assert.equal(k.view, 'settings')
  assert.equal(presses(k), 0)
  await op('reset')
  // The bottom keys and Back go to the Hub, except in Settings, where they drive the screen.
  k = await press('RockerDown')
  assert.deepEqual([k.selected, reports(k).length], [0, 2])
  await menu()
  k = await press('OK')
  assert.equal(k.view, 'settings')
  const settings = (await op('capture')).raw_sha256
  k = await press('RockerDown')
  assert.equal(reports(k).length, 0)
  assert.notEqual((await op('capture')).raw_sha256, settings)
  if (a.build.flags.includes('-DSIM_THEME_PICKER')) {
    // Browse and select via the same coordinates as the remote. No device commands.
    const choose = async (x, y, page) => {
      const result = await op('input', { events: tap(x, y) })
      assert.equal(result.settings_page, page)
      assert.equal(reports(result).length, 0)
      return op('advance', { ms: 300 })
    }
    await choose(120, 100, 2)
    await choose(120, 294, 10)
    const picker = await choose(120, 89, 11)
    assert.equal(picker.theme, 'dark')
    save('picker.png', Buffer.from((await op('capture')).png, 'base64'))
    assert.equal((await choose(120, 99, 11)).theme, 'dark') // gap between swatches
    assert.equal((await press('BackRF')).settings_page, 10)
    await choose(120, 89, 11)
    assert.equal((await choose(179, 99, 10)).theme, 'light')
    assert.equal((await call('state', { session_id: b.session_id })).theme, 'dark')
    for (const page of [2, 0]) assert.equal((await press('BackRF')).settings_page, page)
    console.log('PASS settings and picker through MCP, no RF reports, second session unchanged')
  }
  k = await press('BackRF')
  assert.equal(k.view, 'devices')
  assert.equal(presses(k), 0)
  // With Physical Button Nav the bottom keys do so on every screen, and a held rocker repeats.
  const nav = await call('start', { ...config, options: { ...config.options, physical_nav: true } })
  const navOp = (k, args) => call(k, { session_id: nav.session_id, ...args })
  k = await navOp('input', { events: { type: 'key_down', key: 'RockerDown' } })
  assert.deepEqual([k.selected, reports(k).length], [1, 0])
  assert.equal((await navOp('advance', { ms: 299 })).selected, 1)
  assert.equal((await navOp('advance', { ms: 1 })).selected, 2)
  assert.equal((await navOp('advance', { ms: 150 })).selected, 3)
  await navOp('input', { events: { type: 'key_up', key: 'RockerDown' } })
  assert.equal((await navOp('advance', { ms: 600 })).selected, 3)
  k = await navOp('input', { events: key('BackRF') })
  assert.equal(reports(k).length, 2)
  await navOp('close')
  // In the dark a capacitive key only lights the panel. During the fade it acts, a touch does not.
  await op('reset')
  await op('advance', { until: 'asleep' })
  k = await press('Devices')
  assert.deepEqual([k.view, k.light], ['activities', 1])
  await op('advance', { ms: 30100 })
  k = await op('input', { events: tap(120, 64) })
  assert.deepEqual([k.accepted[0].suppress, k.confirm, k.light], [true, -1, 1])
  await op('advance', { ms: 30100 })
  assert.equal((await press('Devices')).view, 'devices')
  await op('reset')
  console.log('PASS key rules of the remote main loop')
  await op('inject', { change: { lose_ack: true } })
  await op('input', { events: [tap(120, 64), tap(120, 64)] })
  assert.equal((await op('advance', { ms: 900 })).activity, '')
  await op('reset')
  await op('inject', { change: { fail_pan: true } })
  assert.equal((await op('input', { events: key('Devices') })).flipping, 0)
  await op('input', {
    events: [
      { type: 'key_down', key: 'Play' },
      { type: 'down', x: 10, y: 20 },
    ],
  })
  assert.equal((await op('close')).held_rf, 0)
  await call('close', { session_id: b.session_id })
  await failure('state', {}, 'missing_session')
  assert.equal((await call('sessions')).sessions.length, 0)
  console.log('PASS errors, isolation, holds, failed pan, lost reply, reset and cleanup')
} finally {
  await end()
}

// Cross-check motion source against the actual C compositor, independently of the wire assertions.
const runtime = new Runtime()
const s = await runtime.run('test', 'start', config)
const h = runtime.homes.get(s.session_id)
if (out) {
  const { PNG } = createRequire(import.meta.url)('pngjs')
  const decode = (p) => PNG.sync.read(fs.readFileSync(p)).data
  const native = decode(join(import.meta.dirname, 'builds', build_id, 'reference.png'))
  assert(native.equals(decode(join(out, 'home.png'))))
  console.log('PASS native parity 76800 pixels', sha(native))
}
h.input([tap(120, 64), tap(120, 64)], 'test')
h.advance({ until: 'idle', budget_ms: 2000 })
const commands = h.f.raw()
if (s.build.flags.includes('-DSIM_PAGE_DRAG')) {
  const finger = (type, x) => h.input({ type, x, y: 150 }, 'test')
  const heldView = h.f.read().view
  finger('down', 190)
  finger('move', 86)
  h.advance({ frames: 1 })
  assert.notDeepEqual(h.f.raw(), commands)
  finger('move', 190)
  finger('up', 190)
  h.advance({ until: 'idle', budget_ms: 1000 })
  assert.equal(h.f.read().view, heldView)
  assert.equal(sha(h.f.raw()), sha(commands))
  console.log('PASS drag previews its neighbour and returns to the same command page')
}
h.input(swipe, 'test')
h.advance({ frames: 3 })
const mid = h.f.raw()
h.input(key('Back'), 'test')
assert(h.f.matchesPop(mid, commands))
assert(!h.f.matchesPop(commands, commands))
console.log('PASS interruption starts from presented pixels')

// A gear shortcut has a caller, whereas a horizontal swipe follows the page order.
if (s.build.flags.includes('-DSIM_SETTINGS_CALLER')) {
  for (const model of ['Ultimate', 'Elite']) {
    const { session_id } = await runtime.run('routes', 'start', {
      ...config,
      model,
      fixture: 'theatre',
      options: { layout: 'list', theme: 'dark', font: 'large', confirm: false, physical_nav: model === 'Elite' },
    })
    try {
      const step = async (events, local = true) => {
        const result = await runtime.run('routes', 'input', { session_id, events })
        if (local) assert.deepEqual(result.emitted, [])
        return runtime.run('routes', 'advance', { session_id, until: 'idle', budget_ms: 2500 })
      }
      assert.equal((await step(tap(120, 172), false)).activity, '4')
      assert.equal((await step(swipe)).view, 'numpad')
      for (const event of [tap(14, 15), tap(70, 105), tap(120, 100), tap(120, 294), tap(120, 89)])
        await step(event)
      assert.equal((await step(tap(179, 99))).theme, 'light')
      for (const page of [2, 0]) assert.equal((await step(key('BackRF'))).settings_page, page)
      const exit = model === 'Elite' ? { ...swipe, x: 40, to_x: 200 } : key('BackRF')
      assert.equal((await step(exit)).view, 'numpad')
      assert.equal((await step(key('Back'))).view, 'commands')
      await step(key(model === 'Elite' ? 'Devices' : 'Home'))
      assert.equal((await step(swipe)).view, 'settings')
      assert.equal((await step(key('BackRF'))).view, 'devices')
    } finally {
      await runtime.run('routes', 'close', { session_id })
    }
  }
  console.log('PASS Settings caller after theme change and sequential Devices return on both shells')
}

// Cover every pair of language, installed theme, font and layout.
const matrix = []
for (const [l, language] of ['en', 'de', 'fr', 'nl', 'es', 'it', 'he'].entries()) {
  for (const [t, theme] of s.build.themes.entries()) {
    const options = {
      language,
      theme,
      font: ['normal', 'large', 'xlarge'][(l + t) % 3],
      layout: ['list', 'grid', 'carousel'][(l + 2 * t) % 3],
    }
    const a = await runtime.run('matrix', 'start', { ...config, options })
    const session_id = a.session_id
    if (a.theme !== undefined) assert.equal(a.theme, theme)
    const frame = await runtime.run('matrix', 'capture', { session_id })
    assert.equal(a.frame, 1)
    assert.equal(frame.raw_sha256, (await runtime.run('matrix', 'capture', { session_id })).raw_sha256)
    matrix.push({ ...options, hash: frame.raw_sha256 })
    await runtime.run('matrix', 'close', { session_id })
  }
}
save('matrix.json', json(matrix))
console.log('PASS pairwise initial-frame smoke', matrix.length, 'cases')
for (const options of [
  { icons: 'missing' },
  { icons: 'corrupt' },
  { content: 'mixed', language: 'he' },
  { content: 'empty_commands' },
  { content: 'partial' },
]) {
  const a = await runtime.run('matrix', 'start', { ...config, options })
  const session_id = a.session_id
  const frame = await runtime.run('matrix', 'capture', { session_id })
  assert.equal(frame.width, 240)
  save((options.icons ?? options.content) + '.png', Buffer.from(frame.png, 'base64'))
  if (options.content === 'empty_commands') {
    const b = runtime.homes.get(session_id)
    b.input([tap(120, 64), tap(120, 64)], 'matrix')
    b.advance({ ms: 1000 })
    assert.equal(b.f.read().view, 'commands')
  }
  await runtime.run('matrix', 'close', { session_id })
}
console.log('PASS missing and corrupt icon fallback, mixed RTL, empty commands and partial config smoke')
assert.equal(hash(import.meta.dirname, ['builds/' + build_id]), originalBuild)
console.log('PASS unchanged build and asset tree')
