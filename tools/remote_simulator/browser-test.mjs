import { spawn } from 'node:child_process'
import { createRequire } from 'node:module'
import { createInterface } from 'node:readline'
import { client } from './client.mjs'
import assert from 'node:assert/strict'
import { join } from 'node:path'
const require = createRequire(import.meta.url)
const { chromium } = require('playwright'),
  { PNG } = require('pngjs')
const out = process.argv[2],
  build = process.argv[3] ?? 'm2'
const server = spawn(process.execPath, ['server.mjs', build], {
  cwd: import.meta.dirname,
  windowsHide: true,
  stdio: ['ignore', 'pipe', 'inherit'],
})
let browser, mcp
try {
  const lines = createInterface({ input: server.stdout })[Symbol.asyncIterator]()
  const url = (await lines.next()).value
  const instance = (await lines.next()).value.split(' ').at(-1)
  mcp = await client(['--attach', instance])
  const { call } = mcp
  const first = (await call('sessions')).sessions[0]
  const session_id = first.session_id
  const op = (k, a = {}) => call(k, { session_id, ...a })
  await op('inject', { change: { clock_mode: 'manual' } })
  await op('reset')
  browser = await chromium.launch({
    channel: process.env.SIM_BROWSER || 'chrome',
    headless: true,
    args: ['--disable-background-networking'],
  })
  const page = await browser.newPage({ viewport: { width: 1420, height: 1000 } })
  const requests = []
  page.on('pageerror', (e) => console.error(e))
  await page.route('**/*', (route) => {
    if (
      route
        .request()
        .url()
        .startsWith(new URL(url).origin + '/')
    )
      return route.continue()
    requests.push(route.request().url())
    return route.abort()
  })
  await page.goto(url)
  await page.waitForSelector('canvas[data-stamp]')
  const shot = async (name) => {
    const capture = await op('capture')
    await page.waitForFunction(
      ({ id, frame }) => document.querySelector('canvas')?.dataset.stamp?.startsWith(id + '/' + frame + '/'),
      { id: session_id, frame: capture.frame },
    )
    const canvas = await page.locator('canvas').evaluate((el) => el.toDataURL().split(',')[1])
    assert(PNG.sync.read(Buffer.from(canvas, 'base64')).data.equals(PNG.sync.read(capture.png).data))
    await page.screenshot({ path: join(out, name + '.png') })
    console.log(name, capture.frame, capture.raw_sha256)
  }
  await shot('Elite')
  await page.locator('summary').filter({ hasText: 'Compare builds' }).click()
  await page.locator('#compare').click()
  await page.waitForSelector('dialog[open] img')
  assert.match(await page.locator('#delta').innerText(), /changed pixels/)
  await page.locator('dialog button').click()
  await page.locator('summary').filter({ hasText: 'Compare builds' }).click()
  const box = await page.locator('canvas').boundingBox()
  await page.mouse.click(box.x + box.width / 2, box.y + box.height / 5)
  await page.waitForFunction(() => document.querySelector('#info').textContent.includes('Confirm 0'))
  assert.equal((await op('state')).confirm, 0)
  await op('input', { events: { type: 'tap', x: 120, y: 64 } })
  await op('advance', { until: 'idle', budget_ms: 2000 })
  await op('input', { events: { type: 'swipe', x: 190, y: 150, to_x: 80, to_y: 150, duration_ms: 128 } })
  await op('advance', { frames: 3 })
  await shot('Transition')
  await op('input', { events: { type: 'key_down', key: 'VolumeUp' } })
  await mcp.end()
  mcp = await client(['--attach', instance])
  assert.deepEqual((await mcp.call('state', { session_id })).keys, [])
  const ult = await mcp.call('start', { build_id: build, model: 'Ultimate', options: { theme: 'light' } })
  await page.selectOption('#sessions', ult.session_id)
  await page.waitForSelector('.Ultimate canvas[data-stamp]')
  await page.locator('[data-key=Home]').click()
  await page.waitForFunction(() => document.querySelector('#info').textContent.includes('devices'))
  const state = await mcp.call('advance', { session_id: ult.session_id, ms: 350 })
  assert.equal(state.view, 'devices')
  await page.waitForFunction(
    (f) => document.querySelector('canvas').dataset.stamp.includes('/' + f + '/'),
    state.frame,
  )
  await page.screenshot({ path: join(out, 'Ultimate.png') })
  assert.deepEqual(requests, [])
  console.log('PASS shared browser, disconnect cleanup, Ultimate Home, no external page requests')
} finally {
  await browser?.close()
  await mcp?.end()
  server.kill()
}
