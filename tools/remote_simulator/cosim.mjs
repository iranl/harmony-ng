import { execFileSync } from 'node:child_process'
import { join } from 'node:path'
const here = import.meta.dirname
execFileSync(
  'docker',
  [
    'run',
    '--rm',
    '--network=none',
    '--pull=never',
    '--read-only',
    '--cap-drop=ALL',
    '--tmpfs',
    '/tmp:exec,size=600m',
    '--pids-limit=192',
    '-v',
    here + ':/sim:ro',
    '-v',
    join(here, '../../payload/source') + ':/source:ro',
    '-v',
    join(here, '../../tests') + ':/tests:ro',
    'emscripten/emsdk:6.0.13',
    'bash',
    '/sim/cosim/run.sh',
  ],
  { stdio: 'inherit' },
)
