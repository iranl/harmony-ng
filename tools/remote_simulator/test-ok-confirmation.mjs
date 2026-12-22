// Usage: node test-ok-confirmation.mjs <build ID> [power fixture build ID]
import assert from 'node:assert/strict'
import { Runtime } from './runtime.mjs'

const build_id = process.argv[2] ?? 'm2'
const runtime = new Runtime()
const KEY_ENTER = 28
const KEY_OK = 0x160

let passed = 0

function check(condition, message) {
  assert.ok(condition, message)
  passed++
  console.log('PASS:', message)
}

for (const physical_nav of [false, true]) {
  for (const code of [KEY_ENTER, KEY_OK]) {
    const label = `nav=${physical_nav}, code=${code}`
    const s = await runtime.run('test', 'start', {
      build_id,
      model: 'Elite',
      fixture: 'five',
      clock_mode: 'manual',
      options: {
        theme: 'dark',
        layout: 'list',
        font: 'large',
        confirm: true,
        physical_nav,
      },
    })

    const h = runtime.homes.get(s.session_id)

    try {
      h.input({ type: 'tap', x: 120, y: 64 }, 'test')

      check(h.f.read().confirm === 0,
        `${label}: touchscreen confirmation armed`)

      const cursor = h.cursor
      const reports = (kind, after = cursor) =>
        h.log.filter(e => e.cursor > after && e.kind === kind)

      h.f.key(code, 1, 0)

      check(reports('start').length === 1 &&
        reports('start')[0].id === '1',
        `${label}: physical OK starts selected activity`)

      check(h.f.read().confirm === -1,
        `${label}: pending confirmation cleared`)

      h.advance({ ms: 2500 })

      check(h.f.read().activity === '1',
        `${label}: activity transition completed`)

      h.f.key(code, 2, 0)
      h.advance({ ms: 50 })
      h.f.key(code, 2, 0)
      h.advance({ ms: 50 })
      h.f.key(code, 0, 0)

      check(reports('start').length === 1,
        `${label}: repeats do not restart activity`)

      check(reports('button').length === 0,
        `${label}: no leaked RF button reports`)

      const normalCursor = h.cursor

      h.f.key(code, 1, 0)
      h.f.key(code, 0, 0)

      check(reports('button', normalCursor).length === 2,
        `${label}: normal OK restored after release`)

      check(reports('start', normalCursor).length === 0,
        `${label}: normal OK does not switch activity`)
    } finally {
      await runtime.run('test', 'close', {
        session_id: s.session_id,
      })
    }
  }
}

const power_build_id = process.argv[3]

if (power_build_id) {
  for (const physical_nav of [false, true]) {
    for (const code of [KEY_ENTER, KEY_OK]) {
      const label = `power-off nav=${physical_nav}, code=${code}`

      const s = await runtime.run('test', 'start', {
        build_id: power_build_id,
        model: 'Elite',
        fixture: 'five',
        clock_mode: 'manual',
        options: {
          theme: 'original',
          layout: 'list',
          font: 'large',
          confirm: true,
          physical_nav,
        },
      })

      const h = runtime.homes.get(s.session_id)

      try {
        const tap = (x, y) =>
          h.input({ type: 'tap', x, y }, 'test')

        tap(120, 74)
        tap(120, 74)
        h.advance({ ms: 2500 })

        check(h.f.read().activity === '1',
          `${label}: activity started`)

        h.input({ type: 'key', key: 'Back' }, 'test')
        h.advance({ ms: 500 })

        check(h.f.read().view === 'activities',
          `${label}: returned to activities`)

        const cursor = h.cursor
        const reports = (kind, after = cursor) =>
          h.log.filter(e => e.cursor > after && e.kind === kind)

        tap(35, 74)

        check(reports('start').length === 0 &&
          h.f.read().activity === '1',
          `${label}: first power tap does not power off`)

        h.f.key(code, 1, 0)

        check(reports('start').length === 1 &&
          reports('start')[0].id === '-1',
          `${label}: physical OK confirms power off`)

        h.advance({ ms: 2500 })

        check(h.f.read().activity === '-1',
          `${label}: power-off transition completed`)

        h.f.key(code, 2, 0)
        h.advance({ ms: 50 })
        h.f.key(code, 2, 0)
        h.advance({ ms: 50 })
        h.f.key(code, 0, 0)

        check(reports('start').length === 1,
          `${label}: repeats do not trigger another request`)

        check(reports('button').length === 0,
          `${label}: no leaked RF button reports`)

        const normalCursor = h.cursor

        h.f.key(code, 1, 0)
        h.f.key(code, 0, 0)

        check(reports('button', normalCursor).length === 2,
          `${label}: normal OK restored after release`)
      } finally {
        await runtime.run('test', 'close', {
          session_id: s.session_id,
        })
      }
    }
  }
} else {
  console.log('Power-off tests skipped: no power fixture build supplied.')
}

console.log(`TOTAL: ${passed} checks passed, zero failures.`)
