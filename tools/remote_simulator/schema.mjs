export const models = {
  Elite: {
    Activities: 364,
    Devices: 102,
    RockerUp: 78,
    RockerDown: 74,
    Light: 148,
    LightOff: 149,
    Plug: 202,
    PlugOff: 203,
  },
  Ultimate: { Star: 364, Home: 102 },
}
export const common = {
  Back: -1,
  BackRF: 158,
  Power: 116,
  Up: 103,
  Down: 108,
  Left: 105,
  Right: 106,
  OK: 28,
  VolumeUp: 115,
  VolumeDown: 114,
  Mute: 113,
  ChannelUp: 402,
  ChannelDown: 403,
  Play: 207,
  Stop: 128,
  Pause: 119,
  Rewind: 168,
  Forward: 159,
  Record: 167,
  Menu: 139,
  Exit: 174,
  Info: 358,
  Guide: 395,
  DVR: 389,
  Red: 398,
  Green: 399,
  Yellow: 400,
  Blue: 401,
}
const integer = (maximum = 2147483647, minimum = 0) => ({ type: 'integer', minimum, maximum })
const choice = (...values) => ({ type: 'string', enum: values })
const bool = { type: 'boolean' }
const object = (properties, required = []) => ({
  type: 'object',
  properties,
  required,
  additionalProperties: false,
})
const list = (items, maxItems) => ({ type: 'array', items, maxItems, minItems: 1 })
const oneOf = (...options) => ({ oneOf: options })
const point = { x: integer(239), y: integer(319) }
const event = (types, fields) =>
  object({ type: choice(...types), ...fields, delay_ms: integer(5000) }, ['type', ...Object.keys(fields)])
const input = oneOf(
  event(['tap', 'down', 'move', 'up'], point),
  event(['cancel'], {}),
  event(['key', 'key_down', 'key_up'], {
    key: choice(...new Set([...Object.keys(common), ...Object.values(models).flatMap(Object.keys)])),
  }),
  event(['swipe'], { ...point, to_x: point.x, to_y: point.y, duration_ms: integer(2000, 8) }),
)
const identifier = { type: 'string', maxLength: 40, minLength: 1 }
const session = { session_id: identifier }
const write = { ...session, expected_revision: integer() }
export const themes = [
  'dark',
  'light',
  'colourful',
  'original',
  'original-aurora',
  'original-dusk',
  'original-tide',
  'aurora',
  'dusk',
  'tide',
  'classic',
]
const options = object({
  theme: choice(...themes),
  font: choice('normal', 'large', 'xlarge'),
  layout: choice('list', 'grid', 'carousel'),
  language: choice('en', 'de', 'fr', 'nl', 'es', 'it', 'he'),
  confirm: bool,
  pages: bool,
  physical_nav: bool,
  idle_ms: integer(60000, 1000),
  icons: choice('normal', 'missing', 'corrupt'),
  content: choice('normal', 'mixed', 'empty_commands', 'partial'),
})
const fixture = choice('five', 'theatre'),
  seed = integer(),
  clock_mode = choice('manual', 'realtime')
export const faults = ['connected', 'lose_ack', 'fail_pan', 'battery', 'screen', 'docked', 'latency_ms']
export const marks = ['home', 'confirm', 'commands', 'motion', 'numpad', 'devices']
const replay = {
  ...session,
  scenario_id: choice('apple-v1'),
  checkpoints: list(choice(...marks), marks.length),
}
const definitions = {
  replay: [
    'Replay apple-v1 in fresh memory using this session’s configuration.',
    object(replay, ['session_id', 'scenario_id']),
  ],
  compare: [
    'Run apple-v1 against this build and another pinned build. Returns native A, B and difference panels.',
    object(
      {
        ...replay,
        other_build_id: identifier,
        other_model: choice(...Object.keys(models)),
        other_options: options,
      },
      ['session_id', 'scenario_id', 'other_build_id'],
    ),
  ],
  catalog: ['List pinned builds, controls and fidelity limits', object({})],
  sessions: ['List simulated homes in this runtime', object({})],
  start: [
    'Create an isolated home. Manual clock by default.',
    object(
      { build_id: identifier, model: choice(...Object.keys(models)), fixture, seed, clock_mode, options },
      ['build_id', 'model'],
    ),
  ],
  state: ['Read LCD, clock, input, Hub and equipment', object(session, ['session_id'])],
  input: [
    'Native LCD pixels (0..239, 0..319). Delays precede events. Back is a UI shortcut.',
    object({ ...write, events: oneOf(input, list(input, 64)) }, ['session_id', 'events']),
  ],
  advance: [
    'Step milliseconds, 28 ms frame slots or until idle. One selector only.',
    {
      ...object(
        {
          ...write,
          ms: integer(60000),
          frames: integer(2000, 1),
          until: choice('idle', 'asleep'),
          budget_ms: integer(60000, 1),
        },
        ['session_id'],
      ),
      oneOf: ['ms', 'frames', 'until'].map((key) => ({ required: [key] })),
    },
  ],
  capture: [
    'Read a presented RGB565 frame as a native PNG without advancing time',
    object({ ...session, surface: choice('lcd', 'visible') }, ['session_id']),
  ],
  inject: [
    'Script a virtual fault, switch latency, power change or clock mode. Battery in percent.',
    object(
      {
        ...write,
        change: oneOf(
          ...faults.map((k) =>
            object({ [k]: k === 'battery' ? integer(100) : k === 'latency_ms' ? integer(5000, 1) : bool }, [
              k,
            ]),
          ),
          object({ clock_mode }, ['clock_mode']),
          object({ miss_next: bool }, ['miss_next']),
          object(
            { receiver: choice('101', '102'), input: choice('HDMI 1', 'HDMI 2', 'Media Player', 'unknown') },
            ['receiver', 'input'],
          ),
        ),
      },
      ['session_id', 'change'],
    ),
  ],
  events: [
    'Events after cursor, up to 128 per call',
    object({ ...session, cursor: integer(), limit: integer(128, 1), kinds: list(identifier, 16) }, [
      'session_id',
    ]),
  ],
  reset: [
    'Recreate this instance with fresh memory',
    object({ ...write, build_id: identifier, fixture, seed, options }, ['session_id']),
  ],
  close: ['Release inputs and dispose of a home', object(write, ['session_id'])],
}
export const tools = Object.entries(definitions).map(([op, [description, inputSchema]]) => ({
  name: 'hng_sim_' + op,
  description,
  inputSchema,
}))
// The same restricted schema vocabulary drives both clients.
export function valid(s, v) {
  if (
    s.type === 'object' &&
    (!v ||
      typeof v !== 'object' ||
      Array.isArray(v) ||
      !Object.keys(v).every((k) => Object.hasOwn(s.properties, k) && valid(s.properties[k], v[k])))
  )
    return false
  if (s.required && !s.required.every((k) => Object.hasOwn(v, k))) return false
  if (s.oneOf) return s.oneOf.filter((o) => valid(o, v)).length === 1
  if (s.type === 'integer') return Number.isInteger(v) && v >= s.minimum && v <= s.maximum
  if (s.type === 'string')
    return (
      typeof v === 'string' &&
      (s.enum ? s.enum.includes(v) : v.length >= s.minLength && v.length <= s.maxLength)
    )
  if (s.type === 'boolean') return typeof v === 'boolean'
  if (s.type === 'array')
    return (
      Array.isArray(v) &&
      v.length >= s.minItems &&
      v.length <= s.maxItems &&
      v.every((x) => valid(s.items, x))
    )
  return true
}
