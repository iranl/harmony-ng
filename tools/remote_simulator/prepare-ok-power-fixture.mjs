// Usage: node prepare-ok-power-fixture.mjs <source build ID> <target build ID>
import fs from 'node:fs'
import assert from 'node:assert/strict'
import { join, dirname } from 'node:path'
import { fileURLToPath } from 'node:url'
import { hash } from './digest.mjs'

const [sourceId, targetId] = process.argv.slice(2)

for (const id of [sourceId, targetId]) {
  assert(
    id && /^[a-zA-Z0-9][a-zA-Z0-9_-]{0,39}$/.test(id),
    'A valid build ID is required'
  )
}

assert.notEqual(sourceId, targetId)

const here = dirname(fileURLToPath(import.meta.url))
const source = join(here, 'builds', sourceId)
const target = join(here, 'builds', targetId)

assert(!fs.existsSync(target), 'Target build already exists')

const manifest = JSON.parse(
  fs.readFileSync(join(source, 'manifest.json'), 'utf8')
)

assert.equal(manifest.id, sourceId)
assert.equal(hash(source, ['firmware.js']), manifest.firmware)
assert.equal(hash(source, ['data']), manifest.assets)

const config = JSON.parse(
  fs.readFileSync(
    join(source, 'data/remote_rf_config.json'),
    'utf8'
  )
)

assert(config.activities.some(a => a.id === '1'))

config.confirm_keys ??= []

assert(!config.confirm_keys.some(
  k => k.ctx === '1' && k.code === 0x01EC
), 'Power confirmation already configured')

config.confirm_keys.push({
  ctx: '1',
  code: 0x01EC,
})

fs.mkdirSync(target)

for (const name of [
  'firmware.js',
  'compiler.txt',
  'flags.txt',
  'reference.png',
  'data',
]) {
  fs.cpSync(
    join(source, name),
    join(target, name),
    { recursive: true }
  )
}

fs.writeFileSync(
  join(target, 'data/remote_rf_config.json'),
  JSON.stringify(config, null, 2)
)

manifest.id = targetId
manifest.assets = hash(target, ['data'])

assert.equal(hash(target, ['firmware.js']), manifest.firmware)

fs.writeFileSync(
  join(target, 'manifest.json'),
  JSON.stringify(manifest, null, 2)
)

console.log(`Power-off fixture prepared: ${targetId}`)
console.log('Original firmware and build preserved.')
