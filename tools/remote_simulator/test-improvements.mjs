// Comprehensive offline test for all 10 simulator improvements + session visibility/cleanup.
// Usage: node test-improvements.mjs [build_id] [--out <DIR>]
import fs from 'node:fs'
import net from 'node:net'
import { spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { join } from 'node:path'
import { tmpdir } from 'node:os'
import assert from 'node:assert/strict'
import { Runtime } from './runtime.mjs'
import { catalog } from './firmware.mjs'
import { navigateToRoute, ROUTES } from './routes.mjs'
import { applyBookmark, captureBookmark, STARTER_BOOKMARKS } from './bookmarks.mjs'
import { analyzeDiff, compareLiveBookmark } from './scenario.mjs'
import { captureTransitionStrip } from './transitions.mjs'
import { runMatrix } from './matrix.mjs'
import { runScreenChecks } from './checks.mjs'
import { ackAgentInbox, clearAgentInbox, listAgentInbox, submitScreenToAgent } from './agent-inbox.mjs'

const here = import.meta.dirname
const argv = process.argv.slice(2)
const buildId = argv.find((a) => !a.startsWith('-')) ?? 'm2'
let outDir = join(tmpdir(), 'hng-sim-10x-test')
for (let i = 0; i < argv.length; i++) if (argv[i] === '--out' && argv[i + 1]) outDir = argv[++i]
fs.mkdirSync(outDir, { recursive: true })

const pipePath = (instance) =>
  process.platform === 'win32' ? '\\\\.\\pipe\\hng-sim-' + instance : join(tmpdir(), 'hng-sim-' + instance + '.sock')

const rt = new Runtime()

// #1 & #5: Static contract verification of focus-safe shortcuts & integer/compact modes in UI sources.
const html = fs.readFileSync(join(here, 'index.html'), 'utf8')
const js = fs.readFileSync(join(here, 'ui.js'), 'utf8')
const css = fs.readFileSync(join(here, 'style.css'), 'utf8')
assert(html.includes('id="shortcuts"'), 'shortcuts dialog missing')
assert(js.includes('isEditableFocus') && js.includes('isButtonFocus') && js.includes('heldKeys'), 'focus-safe key guards missing')
assert(html.includes('data-scale="1x"') && html.includes('data-scale="2x"') && html.includes('data-scale="3x"') && html.includes('id="compact"'), 'integer/compact controls missing')
assert(css.includes('.lcd-only.scale-1') && css.includes('width: 240px') && css.includes('.lcd-only.scale-3') && css.includes('body.compact'), 'integer/compact CSS rules missing')
assert(css.includes('image-rendering: pixelated'), 'pixelated rendering missing')
console.log('PASS #1 & #5 focus-safe shortcuts + integer LCD (1x/2x/3x) & compact CSS contracts')

// #2 & #9: Firmware-derived probe_ui + dryTap overlay agreement + checks.mjs
for (const [name, model, fixture, opts, route, arg] of [
  ['home', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'home', null],
  ['hero', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'hero', 0],
  ['grid', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'grid', 2],
  ['devices', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'devices', null],
  ['device_detail', 'Ultimate', 'theatre', { theme: 'light', font: 'large', confirm: false }, 'device_detail', 1],
  ['numpad', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'numpad', null],
  ['settings', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'settings', null],
  ['menu', 'Elite', 'theatre', { theme: 'dark', font: 'normal', confirm: false }, 'menu', null],
]) {
  const s = await rt.run('test', 'start', { build_id: buildId, model, fixture, clock_mode: 'manual', options: opts })
  const home = rt.homes.get(s.session_id)
  await navigateToRoute(home, route, arg, 'test')
  const beforeRaw = home.f.raw()
  const r = runScreenChecks(home, name, { verifyTaps: true })
  assert(home.f.raw().equals(beforeRaw), `probe/dryTap mutated framebuffer on ${name}`)
  assert(r.region_count > 0, `expected firmware-derived regions on ${name}`)
  if (!r.passed) {
    console.error(`FAIL #2/#9 on ${name}:`, r.errors)
    throw Error(`checks failed on ${name}`)
  }
  console.log(`PASS #2/#9 ${name.padEnd(14)} regions=${r.region_count} verified_taps=${r.verified_taps} warnings=${r.warnings.length}`)
  await rt.run('test', 'close', { session_id: s.session_id })
}

// #4: Quick routes exercise real navigation paths
{
  const s = await rt.run('test', 'start', { build_id: buildId, model: 'Ultimate', fixture: 'theatre', clock_mode: 'manual', options: { theme: 'light', font: 'large', confirm: false } })
  const home = rt.homes.get(s.session_id)
  assert.equal((await navigateToRoute(home, 'home')).view, 'activities')
  assert.equal((await navigateToRoute(home, 'hero', 0)).view, 'commands')
  assert.equal((await navigateToRoute(home, 'grid', 2)).activity, '4')
  const dv = await navigateToRoute(home, 'devices')
  assert.equal(dv.view, 'devices')
  assert.equal(dv.device, -1)
  const dd = await navigateToRoute(home, 'device_detail', 1)
  assert.equal(dd.view, 'devices')
  assert.equal(dd.device, 1)
  assert.equal((await navigateToRoute(home, 'numpad')).view, 'numpad')
  assert.equal((await navigateToRoute(home, 'settings')).view, 'settings')
  await rt.run('test', 'close', { session_id: s.session_id })
  console.log('PASS #4 all quick routes via real inputs (' + ROUTES.length + ' defined)')
}

// #3: Reproducible BookmarkV1 capture / JSON round-trip / restore (zero secrets)
{
  const s = await rt.run('test', 'start', { build_id: buildId, model: 'Elite', fixture: 'five', clock_mode: 'manual', options: { theme: 'dark', font: 'large', confirm: true } })
  const home = rt.homes.get(s.session_id)
  await navigateToRoute(home, 'device_detail', 0)
  home.input({ type: 'swipe', x: 120, y: 240, to_x: 120, to_y: 80, duration_ms: 400 }, 'test')
  home.advance({ until: 'idle', budget_ms: 1200 })
  const origScroll = home.f.read().scroll_px
  const bm = captureBookmark(home, 'AVR Scrolled')
  const json = JSON.stringify(bm)
  assert(!/token|secret|password|key|ssh|10\.0\.|192\.168\./i.test(json), 'bookmark leaked sensitive field')
  await rt.run('test', 'close', { session_id: s.session_id })
  const restored = await applyBookmark(rt, 'test', null, JSON.parse(json), buildId)
  assert.equal(restored.state.view, 'devices')
  assert.equal(restored.state.device, 0)
  assert(Math.abs(restored.state.scroll_px - origScroll) <= 20, `scroll mismatch: ${restored.state.scroll_px} vs ${origScroll}`)
  await rt.run('test', 'close', { session_id: restored.state.session_id })
  console.log(`PASS #3 BookmarkV1 round-trip (view=devices, device=0, scroll_px=${restored.state.scroll_px}~=${origScroll})`)
}

// #3b: Session visibility, pinning, auto-eviction & pruneSessions (prevents session_limit)
{
  const primary = await rt.run('shell', 'start', { build_id: buildId, model: 'Elite', fixture: 'theatre', clock_mode: 'manual' })
  rt.pinSession(primary.session_id, true, 'primary')
  for (let i = 0; i < 6; i++) {
    await rt.run('reviewer', 'start', { build_id: buildId, model: 'Ultimate', fixture: 'five', clock_mode: 'manual' })
  }
  assert.equal(rt.homes.size, 7, 'should allow >4 concurrent review sessions')
  const meta = rt.listSessionMeta()
  assert.equal(meta.find((m) => m.id === primary.session_id).pinned, true)
  const pruned = rt.pruneSessions({ ownerOnly: false })
  assert.equal(pruned.closed_ids.length, 6)
  assert.deepEqual(pruned.kept_ids, [primary.session_id], 'pinned primary session must never be pruned')
  assert(rt.homes.has(primary.session_id))
  await rt.run('shell', 'close', { session_id: primary.session_id })
  console.log('PASS #3b session pinning, >4 sessions, and safe test-session prune')
}

// #6: Synchronized before/after live comparison & RGB565 heatmap
{
  const bmA = STARTER_BOOKMARKS[0]
  const same = await compareLiveBookmark(rt, applyBookmark, bmA, buildId, buildId)
  assert.equal(same.changed_pixels, 0)
  assert.equal(same.band_only_pixels, 0)
  assert.equal(same.structural_pixels, 0)
  const aBuf = await applyBookmark(rt, 'cmp', null, bmA, buildId)
  const bmB = { ...bmA, options: { ...bmA.options, theme: 'dark' } }
  const bBuf = await applyBookmark(rt, 'cmp', null, bmB, buildId)
  const d = analyzeDiff(rt.homes.get(aBuf.state.session_id).f.raw(), rt.homes.get(bBuf.state.session_id).f.raw())
  assert(d.changed_pixels > 0)
  assert.equal(d.changed_pixels, d.band_only_pixels + d.structural_pixels)
  const triptych = Buffer.from(d.png, 'base64')
  const heatmap = Buffer.from(d.heatmap_png, 'base64')
  assert.equal(triptych.readUInt32BE(16), 720)
  assert.equal(heatmap.readUInt32BE(16), 240)
  fs.writeFileSync(join(outDir, 'compare-triptych.png'), triptych)
  fs.writeFileSync(join(outDir, 'compare-heatmap.png'), heatmap)
  await rt.run('cmp', 'close', { session_id: aBuf.state.session_id })
  await rt.run('cmp', 'close', { session_id: bBuf.state.session_id })
  console.log(`PASS #6 live compare + heatmap (changed=${d.changed_pixels}px, band_only=${d.band_only_pixels}, structural=${d.structural_pixels})`)
}

// #7: Deterministic transition frame capture & timestamped contact strip PNG
{
  const bm = { ...STARTER_BOOKMARKS[0], model: 'Elite', options: { ...STARTER_BOOKMARKS[0].options, theme: 'dark' } }
  const t1 = await captureTransitionStrip(rt, bm, 'swipe_left', { buildId })
  const t2 = await captureTransitionStrip(rt, bm, 'swipe_left', { buildId })
  assert.equal(t1.strip_sha256, t2.strip_sha256, 'transition strip must be deterministic')
  assert(t1.frame_count >= 2)
  fs.writeFileSync(join(outDir, 'transition-swipe_left.png'), Buffer.from(t1.png, 'base64'))
  const tSleep = await captureTransitionStrip(rt, bm, 'sleep_fade', { buildId })
  assert(tSleep.frame_count >= 2)
  fs.writeFileSync(join(outDir, 'transition-sleep_fade.png'), Buffer.from(tSleep.png, 'base64'))
  console.log(`PASS #7 deterministic transition strip (swipe_left: ${t1.frame_count} frames, ${t1.duration_ms}ms, ghost=${t1.total_ghost_pixels}px)`)
}

// #8: Configurable labelled matrix contact sheet with build identities
{
  const themes = (catalog.get(buildId)?.meta?.themes ?? ['dark', 'light']).slice(0, 3)
  const res = await runMatrix(buildId, { themes, routes: ['hero', 'grid'], fonts: ['large'], models: ['Ultimate'], cols: 3, scale: 1 })
  assert.equal(res.screens.length, themes.length * 2)
  const pngPath = join(outDir, 'matrix-custom.png')
  fs.writeFileSync(pngPath, res.sheet.png)
  assert.equal(res.sheet.png.readUInt32BE(16) > 720, true)
  console.log(`PASS #8 configurable labelled matrix (${res.screens.length} tiles, ${res.sheet.width}x${res.sheet.height})`)
}

// #11: Rapid screen-to-agent submission inbox (note + pinned region + annotated PNG + CLI)
{
  const inboxDir = join(outDir, 'inbox-test')
  clearAgentInbox({ inboxDir })
  const s = await rt.run('test', 'start', {
    build_id: buildId,
    model: 'Ultimate',
    fixture: 'theatre',
    clock_mode: 'manual',
    options: { theme: 'light', font: 'large', confirm: false },
  })
  const home = rt.homes.get(s.session_id)
  await navigateToRoute(home, 'hero', 0)
  const sub = submitScreenToAgent(home, {
    note: 'Apple TV row spacing looks crisp — verify 2x alignment',
    selection: { x: 12, y: 230, w: 216, h: 34 },
    includeOverlay: true,
    inboxDir,
  })
  assert.equal(sub.id, 'shot-001')
  assert.equal(sub.status, 'pending')
  assert(fs.existsSync(sub.record.native_png))
  assert(fs.existsSync(sub.record.scaled_png))
  assert(fs.existsSync(sub.record.annotated_png))
  assert(fs.existsSync(sub.latest_png))
  assert(fs.existsSync(sub.latest_md))
  assert.equal(fs.readFileSync(sub.record.native_png).readUInt32BE(16), 240)
  assert.equal(fs.readFileSync(sub.record.scaled_png).readUInt32BE(16), 480)
  assert.equal(fs.readFileSync(sub.record.annotated_png).readUInt32BE(16), 480)
  assert(sub.record.overlapping_targets.some((t) => t.kind === 'hero_device' && t.index === 1))
  assert.equal(listAgentInbox({ inboxDir, pendingOnly: true }).length, 1)
  fs.copyFileSync(sub.record.annotated_png, join(outDir, 'shot-001-annotated.png'))
  const ack = ackAgentInbox({ inboxDir, id: sub.id })
  assert.equal(ack.acked, 1)
  assert.equal(ack.pending, 0)
  await rt.run('test', 'close', { session_id: s.session_id })
  console.log('PASS #11 agent inbox submission (native + 2x + annotated + latest.md + ack)')
}

// #10 + HTTP server endpoints on isolated ephemeral port (NEVER 55090!)
{
  const server = spawn(process.execPath, ['server.mjs', buildId], {
    cwd: here,
    env: { ...process.env, SIM_PORT: '0' },
    windowsHide: true,
    stdio: ['ignore', 'pipe', 'inherit'],
  })
  try {
    const lines = createInterface({ input: server.stdout })[Symbol.asyncIterator]()
    const url = (await lines.next()).value
    const instance = (await lines.next()).value.split(' ').at(-1)
    const token = new URL(url).hash.slice(1)
    const origin = new URL(url).origin
    const client = '11111111-1111-4111-8111-111111111111'
    const post = async (op, args = {}) => {
      const r = await fetch(origin + '/api', {
        method: 'POST',
        headers: { 'X-Simulator': token, Origin: origin },
        body: JSON.stringify({ client, op, args }),
      })
      assert.equal(r.status, 200, `${op} HTTP status`)
      return r.json()
    }
    const w = await post('watch', {})
    const sid = w.state.session_id
    assert.equal(w.sessions[0].pinned, true, 'initial shell session should be pinned')
    const rtRes = await post('route', { session_id: sid, route: 'hero' })
    assert.equal(rtRes.view, 'commands')
    const pr = await post('probe', { session_id: sid, x: 120, y: 260 })
    assert(pr.point?.rgb565?.startsWith('0x'))
    const cmp = await post('compare_live', { session_id: sid, other_build_id: buildId })
    assert.equal(cmp.changed_pixels, 0)
    const ts = await post('transition_strip', { session_id: sid, action: 'back' })
    assert(ts.frame_count >= 2)
    const sub = await post('submit_agent', {
      session_id: sid,
      note: 'HTTP quick-send test',
      selection: { x: 10, y: 44, w: 220, h: 140 },
      include_overlay: false,
    })
    assert.equal(sub.status, 'pending')
    const ib = await post('agent_inbox', { action: 'list', pending_only: true })
    assert(ib.pending_count >= 1)
    await post('agent_inbox', { action: 'ack', id: sub.id })
    const iterOut = join(outDir, 'iter-test')
    const sock = net.connect(pipePath(instance))
    await new Promise((r) => sock.once('connect', r))
    sock.end()
    await new Promise((resolve, reject) => {
      const p = spawn(process.execPath, ['iterate.mjs', buildId, '--out', iterOut, '--attach', instance], {
        cwd: here,
        windowsHide: true,
        stdio: 'inherit',
      })
      p.on('exit', (code) => (code === 0 ? resolve() : reject(Error('iterate failed: ' + code))))
    })
    const wAfter = await post('watch', { session_id: sid })
    assert.equal(wAfter.state.session_id, sid, 'hot-swap must preserve live session_id')
    assert.equal(wAfter.state.view, 'commands', 'hot-swap must preserve view')
    const report = JSON.parse(fs.readFileSync(join(iterOut, buildId, 'report.json'), 'utf8'))
    assert.equal(report.hit_tests_passed, true)
    assert.equal(report.checks_passed, true)
    assert(fs.existsSync(join(iterOut, buildId, 'summary.md')))
    console.log('PASS #10 server API + submit_agent + iterate.mjs summary + live hot-swap preservation')
  } finally {
    server.kill()
  }
}

console.log('ALL 10 IMPROVEMENTS VERIFIED SUCCESSFULLY ->', outDir)
