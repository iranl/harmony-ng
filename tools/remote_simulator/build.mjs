import fs from 'node:fs'
import { resolve, join } from 'node:path'
import { execFileSync } from 'node:child_process'
import { hash } from './digest.mjs'

const here = import.meta.dirname,
  repo = resolve(process.argv[2] || join(here, '../..'))
const id = process.argv[3] || 'm2'
if (!/^[a-z0-9][a-z0-9_-]{0,31}$/.test(id)) throw Error('Invalid build name')
const dir = join(here, 'builds', id)
fs.mkdirSync(dir, { recursive: true })
if (fs.existsSync(join(dir, 'manifest.json'))) throw Error('Use a fresh build name. Builds are immutable.')
const mounts = {
  LICENSE: 'LICENSE',
  source: 'payload/source',
  remote_render: 'tools/remote_render',
  themes: 'remote/themes',
  'theme-sources': 'build/vendor/theme-sources',
}
const rev = process.argv[4]
const git = (...args) => execFileSync('git', ['-C', repo, ...args], { encoding: 'utf8' }).trim()
const commit = git('rev-parse', '--verify', '--end-of-options', (rev || 'HEAD') + '^{commit}')
let src = repo
if (rev) {
  src = fs.mkdtempSync(join(dir, 'snapshot-'))
  const archive = join(src, 'source.tar')
  git('archive', '--format=tar', '-o', archive, commit, '--', ...Object.values(mounts))
  execFileSync('tar', ['-xf', archive, '-C', src])
}
const inputs = () => [
  hash(src, Object.values(mounts)),
  hash(here, ['build.sh', 'compat', 'host.c', 'fixture.json', 'fixture-theatre.json']),
]
const before = inputs()
const themeHash = hash(src, ['remote/themes', 'build/vendor/theme-sources'])
const buildsDir = join(here, 'builds')
let themeCache = null
if (fs.existsSync(buildsDir)) {
  for (const name of fs.readdirSync(buildsDir)) {
    const candidate = join(buildsDir, name)
    const manifestPath = join(candidate, 'manifest.json')
    const cachedThemes = join(candidate, 'data', 'themes')
    if (!fs.existsSync(manifestPath) || !fs.existsSync(cachedThemes)) continue
    try {
      const m = JSON.parse(fs.readFileSync(manifestPath, 'utf8'))
      if (m.themes_source === themeHash) {
        themeCache = cachedThemes
        break
      }
    } catch {}
  }
}
const image = 'emscripten/emsdk:6.0.13'
// On Linux the build output belongs to the caller, not to root.
const user = process.getuid ? ['--user', process.getuid() + ':' + process.getgid(), '-e', 'HOME=/tmp'] : []
const cacheArgs = themeCache ? ['-v', themeCache + ':/theme-cache:ro', '-e', 'USE_THEME_CACHE=1'] : []
if (themeCache) console.log('Reusing cached themes from', themeCache)
execFileSync(
  'docker',
  [
    'run',
    '--rm',
    '--pull=never',
    '--network=none',
    ...user,
    ...cacheArgs,
    ...Object.entries(mounts).flatMap(([name, path]) => ['-v', join(src, path) + ':/src/' + name + ':ro']),
    '-v',
    here + ':/sim:ro',
    '-v',
    dir + ':/out',
    image,
    'bash',
    '/sim/build.sh',
  ],
  { stdio: 'inherit' },
)
if (String(inputs()) !== String(before)) throw Error('Inputs changed during build')
const meta = {
  id,
  commit,
  image,
  mode: rev ? 'archive' : 'worktree',
  rf_reports: true,
  source: before[0],
  adapter: before[1],
  themes_source: themeHash,
  assets: hash(dir, ['data']),
  firmware: hash(dir, ['firmware.js']),
  compiler: fs.readFileSync(join(dir, 'compiler.txt'), 'utf8').split('\n')[0],
  flags: fs.readFileSync(join(dir, 'flags.txt'), 'utf8').trim().split('\n'),
}
fs.writeFileSync(join(dir, 'manifest.json'), JSON.stringify(meta, null, 2))
console.log(meta)
