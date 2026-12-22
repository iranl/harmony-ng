import { randomUUID } from 'node:crypto'
import { catalog, firmware, refreshCatalog } from './firmware.mjs'
import { common, models, faults, tools, valid, marks } from './schema.mjs'
import { scenario, compare } from './scenario.mjs'
import { sha, png } from './frame.mjs'

const FRAME = 28,
  FADE = 500, // BL_FADE_OUT_MS in remote_power.h
  MAX_TIME = 86400000
const fidelity = {
  lcd: 'firmware',
  touch: 'firmware recognizers, modeled delivery',
  motion: 'firmware compositor, modeled refresh',
  hub: 'scripted',
  equipment: 'modeled subset',
  power: 'modeled',
  shell: 'approximate, capacitive mapping provisional',
  unavailable: ['hardware', 'real RF', 'persistent setup changes', 'OTA', 'handset PNG', 'physical timing'],
}
const check = (v, code = 'invalid_arguments') => {
  if (!v) throw Error(code)
}
function expand(sequence) {
  const result = []
  for (const e of [sequence].flat()) {
    const { type, x, y, key, delay_ms = 0, duration_ms } = e
    if (type === 'tap' || type === 'swipe') {
      result.push({ type: 'down', x, y, delay_ms })
      if (type === 'swipe') {
        const n = Math.min(32, Math.ceil(duration_ms / 16))
        for (let i = 1; i <= n; i++)
          result.push({
            type: 'move',
            x: Math.round(x + ((e.to_x - x) * i) / n),
            y: Math.round(y + ((e.to_y - y) * i) / n),
            delay_ms: Math.round((i * duration_ms) / n) - Math.round(((i - 1) * duration_ms) / n),
          })
      }
      result.push({ type: 'up', x: e.to_x ?? x, y: e.to_y ?? y, delay_ms: type === 'tap' ? 56 : 0 })
    } else if (type === 'key')
      result.push({ type: 'key_down', key, delay_ms }, { type: 'key_up', key, delay_ms: 0 })
    else result.push({ delay_ms, ...e })
  }
  return result
}
function equipment() {
  const unit = () => ({ power: false, input: null, volume: 20, mute: false, transport: 'stop' })
  return { 101: unit(), 102: unit(), 103: unit(), 104: unit() }
}
class Home {
  constructor(config, owner, id = randomUUID()) {
    this.config = config
    this.owner = owner
    this.id = id
    this.generation = randomUUID()
    this.codes = { ...common, ...models[config.model] }
    this.log = []
    this.cursor = this.rev = this.ms = this.last = 0
    this.light = 1
    this.miss = false
    this.motionStart = null
    this.keys = new Map()
    this.contact = null
    this.equipment = equipment()
  }
  async init() {
    this.f = await firmware(this.config.build_id, this.config.options, (e) => this.receive(e), this.config.fixture)
    this.frame = this.f.read().frame
    this.emit({ kind: 'ready', frame: this.frame })
    return this
  }
  emit(event) {
    this.log.push({ ...event, ms: this.ms, cursor: ++this.cursor })
    if (this.log.length > 1024) this.log.shift()
  }
  receive(e) {
    this.emit(e)
    if (e.kind === 'ack') {
      for (const id of ['101', '103', '104']) this.equipment[id].power = e.id !== '-1'
      if (e.id === '1') {
        this.equipment['101'].input = 'Media Player'
        this.equipment['103'].input = 'HDMI 1'
        this.equipment['104'].transport = 'play'
      }
      return
    }
    if (!this.f?.read().connected) return
    let unit = this.equipment[e.id],
      label = e.label
    if (e.kind === 'button' && e.value) {
      label = { 233: 'VolumeUp', 234: 'VolumeDown', 226: 'Mute', 176: 'Play', 177: 'Pause', 183: 'Stop' }[
        e.index
      ]
      if (!label || (e.value === 2 && label === 'Mute')) return
      unit =
        this.equipment[e.id] ?? this.equipment[label.startsWith('Volume') || label === 'Mute' ? '101' : '104']
    } else if (e.kind === 'command' && e.value !== 16) unit = this.equipment['104']
    else if (e.kind !== 'device') return
    if (!unit) return
    if (this.miss) {
      this.miss = false
      this.emit({ kind: 'missed', label })
      return
    }
    if (label.startsWith('Input ')) unit.input = label.slice(6)
    if (label === 'PowerToggle') unit.power = !unit.power
    if (label === 'PowerOff' || label === 'PowerOn') unit.power = label === 'PowerOn'
    if (label === 'Mute') unit.mute = !unit.mute
    if (label === 'VolumeUp' || label === 'VolumeDown')
      unit.volume = Math.min(100, Math.max(0, unit.volume + (label === 'VolumeUp' ? 1 : -1)))
    if (['Play', 'Pause', 'Stop'].includes(label)) unit.transport = label.toLowerCase()
  }
  presented() {
    const { frame, transition, view } = this.f.read()
    if (!transition) this.motionStart = null
    else if (this.motionStart?.view !== view) this.motionStart = { view, ms: this.ms, frame }
    if (frame !== this.frame) {
      this.frame = frame
      this.emit({ kind: 'present', frame })
    }
  }
  state() {
    return {
      session_id: this.id,
      revision: this.rev,
      ...this.config,
      ms: this.ms,
      ...this.f.read(),
      light: this.light,
      motion_ms: this.motionStart ? this.ms - this.motionStart.ms : 0,
      motion_frame: this.motionStart ? this.frame - this.motionStart.frame + 1 : 0,
      contact: this.contact ? { x: this.contact.x, y: this.contact.y, target: this.contact.target } : null,
      keys: [...this.keys.keys()],
      miss_next: this.miss,
      equipment: this.equipment,
      cursor: this.cursor,
      last_event: this.log.at(-1),
    }
  }
  power(on) {
    if (!on) {
      this.f.inject(4, 0)
      this.light = 0
      this.emit({ kind: 'blank' })
    } else {
      if (!this.light) {
        this.f.inject(4, 1)
        this.presented()
      }
      this.light = 1
      this.last = this.ms
      this.emit({ kind: 'light' })
    }
  }
  advance({ ms, frames, until, budget_ms = 60000 }) {
    const span = ms ?? (frames ? frames * FRAME : budget_ms)
    check(span <= budget_ms && this.ms + span <= MAX_TIME, 'budget_exceeded')
    const begin = this.ms,
      frame = this.frame
    const done = () => {
      if (!until) return false
      if (until === 'asleep') return this.light === 0
      const f = this.f.read()
      return !(
        f.transition ||
        f.scrolling ||
        f.switching ||
        (this.light && f.dirty) ||
        this.keys.size ||
        this.contact
      )
    }
    while (this.ms - begin < span && !done()) {
      this.ms++
      const refresh = this.ms % FRAME === 0
      this.f.tick(this.ms, +refresh)
      if (refresh) this.presented()
      if (this.keys.size || this.contact) this.last = this.ms
      const fade = this.ms - this.last - this.config.options.idle_ms
      if (this.light && fade >= 0) {
        if (fade === 0) this.emit({ kind: 'fade' })
        if (fade >= FADE) this.power(false)
        else this.light = 1 - (fade + 1) / (FADE + 1)
      }
    }
    return {
      elapsed_ms: this.ms - begin,
      presentations: this.frame - frame,
      reason: until ? (done() ? until : 'budget') : 'duration',
    }
  }
  input(events, client) {
    const seq = expand(events),
      held = new Map(this.keys)
    let contact = this.contact?.client,
      total = 0
    // Validate the entire sequence before advancing or dispatching anything.
    for (const e of seq) {
      total += e.delay_ms
      if (e.key) {
        check(Object.hasOwn(this.codes, e.key), 'unsupported_control')
        if (e.type === 'key_down') {
          check(!held.has(e.key), 'already_held')
          held.set(e.key, { client })
        } else {
          check(held.get(e.key)?.client === client, 'not_held')
          held.delete(e.key)
        }
      } else if (e.type === 'down') {
        check(!contact, 'already_held')
        contact = client
      } else {
        check(contact === client, 'not_held')
        if (e.type !== 'move') contact = null
      }
    }
    check(seq.length <= 256 && total <= 10000 && this.ms + total <= MAX_TIME, 'budget_exceeded')
    const cursor = this.cursor
    for (const e of seq) {
      if (e.delay_ms) this.advance({ ms: e.delay_ms })
      this.dispatch(e, client)
    }
    return {
      accepted: this.log.filter((e) => e.cursor > cursor && e.kind === 'input'),
      emitted: this.log.filter((e) => e.cursor > cursor && !['input', 'present'].includes(e.kind)),
    }
  }
  dispatch(e, client, cancel = false) {
    const { key, type, x = 0, y = 0 } = e
    this.last = this.ms
    const down = type === 'down' || type === 'key_down'
    const wake = down && this.light < 1
    const dark = this.light === 0
    // A touch that finds the panel dark or fading only lights it, and so does a capacitive key in
    // the dark. Any other key goes to the Hub first, then the panel lights (remote_main.c).
    const capacitive = [364, 102].includes(this.codes[key])
    const held = key ? this.keys.get(key) : this.contact
    const suppress = (wake && (key ? dark && capacitive : true)) || held?.suppress || false
    const target = key ?? (suppress || type === 'cancel' ? -1 : this.f.hit(x, y))
    this.emit({ ...e, kind: 'input', target, suppress, cancel })
    const keyFirst = wake && dark && key && !suppress
    if (wake && !keyFirst) this.power(true)
    if (key) {
      if (down) this.keys.set(key, { client, suppress })
      else this.keys.delete(key)
      if (!suppress) this.f.key(this.codes[key], +down, +cancel)
      if (keyFirst) this.power(true)
    } else {
      this.contact = type === 'up' || type === 'cancel' ? null : { client, x, y, suppress, target }
      if (!suppress) this.f.touch(['down', 'move', 'up', 'cancel'].indexOf(type), x, y)
    }
    this.presented()
  }
  release(client) {
    const cursor = this.cursor
    if (this.contact && (!client || this.contact.client === client))
      this.dispatch({ type: 'cancel' }, client, true)
    for (const [key, k] of this.keys)
      if (!client || k.client === client) this.dispatch({ type: 'key_up', key }, client, true)
    if (cursor !== this.cursor) this.rev++
  }
  probe(qx = -1, qy = -1) {
    return this.f.probe ? this.f.probe(qx, qy) : { view: this.f.read().view, regions: [] }
  }
  dryTap(x, y) {
    return this.f.dryTap ? this.f.dryTap(x, y) : null
  }
  capture(surface = 'lcd') {
    const raw = this.f.raw(),
      image = png(raw, surface === 'visible' ? this.light : 1)
    return {
      session_id: this.id,
      revision: this.rev,
      ms: this.ms,
      frame: this.frame,
      cursor: this.cursor,
      surface,
      width: 240,
      height: 320,
      color: 'RGB565LE',
      raw_sha256: sha(raw),
      sha256: sha(image),
      png: image.toString('base64'),
    }
  }
}
export class Runtime {
  homes = new Map()
  closed = new Set()
  sessionMeta = new Map()
  maxSessions = 12
  createdSeq = 0
  pinSession(id, pinned = true, ownerKind = null) {
    const m = this.sessionMeta.get(id)
    if (!m) return false
    m.pinned = !!pinned
    if (ownerKind) m.owner_kind = ownerKind
    return true
  }
  listSessionMeta() {
    return [...this.homes.values()].map((h) => {
      const m = this.sessionMeta.get(h.id) ?? { owner_kind: h.owner === 'shell' ? 'shell' : 'test', pinned: false }
      return {
        id: h.id,
        model: h.config.model,
        fixture: h.config.fixture,
        build_id: h.config.build_id,
        view: h.f.read().view,
        owner_kind: m.owner_kind,
        pinned: !!m.pinned,
      }
    })
  }
  pruneSessions({ ownerOnly = false, client = null } = {}) {
    const closed_ids = []
    const kept_ids = []
    for (const [id, h] of [...this.homes.entries()]) {
      const m = this.sessionMeta.get(id) ?? { owner_kind: 'test', pinned: false }
      const protectedSession = m.pinned || m.owner_kind === 'primary'
      const ownerMatch = !ownerOnly || (client && h.owner === client)
      if (!protectedSession && ownerMatch) {
        h.release()
        this.homes.delete(id)
        this.sessionMeta.delete(id)
        this.closed.add(id)
        if (this.closed.size > 64) this.closed.delete(this.closed.values().next().value)
        closed_ids.push(id)
      } else {
        kept_ids.push(id)
      }
    }
    return { closed_ids, kept_ids, remaining: this.homes.size }
  }
  async call(client, op, a) {
    if (op === 'schema') return tools
    try {
      const tool = tools.find((t) => t.name === op)
      check(tool, 'unknown_tool')
      check(valid(tool.inputSchema, a))
      return { simulated: true, protocol: 1, hub: 'scripted', ...(await this.run(client, op.slice(8), a)) }
    } catch (error) {
      return { simulated: true, error: /^[a-z_]+$/.test(error.message) ? error.message : 'runtime_failure' }
    }
  }
  async run(client, op, a) {
    if (op === 'catalog') {
      refreshCatalog()
      return {
        builds: [...catalog.values()].map((b) => b.meta),
        models,
        common,
        fidelity,
        fixtures: ['five', 'theatre'],
        frame_ms: FRAME,
        scenarios: { 'apple-v1': marks },
      }
    }
    if (op === 'sessions')
      return {
        policy: 'This process and explicitly attached clients only',
        sessions: [...this.homes.values()].map((s) => s.state()),
      }
    if (op === 'start') {
      if (this.homes.size >= this.maxSessions) {
        const oldest = [...this.homes.values()]
          .filter((h) => {
            const m = this.sessionMeta.get(h.id)
            return h.owner === client && (!m || (!m.pinned && m.owner_kind !== 'primary'))
          })
          .sort((x, y) => (this.sessionMeta.get(x.id)?.seq ?? 0) - (this.sessionMeta.get(y.id)?.seq ?? 0))[0]
        if (oldest) {
          oldest.release()
          this.homes.delete(oldest.id)
          this.sessionMeta.delete(oldest.id)
          this.closed.add(oldest.id)
        }
      }
      check(this.homes.size < this.maxSessions, 'session_limit')
      if (!catalog.has(a.build_id)) refreshCatalog()
      check(catalog.has(a.build_id), 'missing_build')
      const config = {
        fixture: 'five',
        seed: 1,
        clock_mode: 'manual',
        ...a,
        options: { idle_ms: 30000, ...a.options },
      }
      const s = await new Home(config, client).init()
      this.homes.set(s.id, s)
      this.sessionMeta.set(s.id, {
        owner_kind: client === 'shell' ? 'shell' : 'test',
        pinned: false,
        seq: ++this.createdSeq,
      })
      return { ...s.state(), build: catalog.get(a.build_id).meta, fidelity }
    }
    const s = this.homes.get(a.session_id)
    if (op === 'close' && this.closed.has(a.session_id)) return { closed: true, remaining: this.homes.size }
    check(s, 'missing_session')
    check(a.expected_revision === undefined || s.rev === a.expected_revision, 'stale_revision')
    if (op === 'close') {
      s.release()
      this.homes.delete(s.id)
      this.sessionMeta.delete(s.id)
      this.closed.add(s.id)
      if (this.closed.size > 64) this.closed.delete(this.closed.values().next().value)
      return {
        closed: true,
        remaining: this.homes.size,
        keys: s.keys.size,
        contact: s.contact,
        held_rf: s.f.read().held_rf,
      }
    }
    if (op === 'state') return s.state()
    if (op === 'replay' || op === 'compare') {
      if (a.other_build_id) check(catalog.has(a.other_build_id), 'missing_build')
      const run = async (config) => scenario(await new Home(config, 'trace').init(), a.checkpoints ?? marks)
      const left = await run(s.config)
      if (op === 'replay') return { scenario_id: a.scenario_id, checkpoints: left.map((x) => x.summary) }
      const right = await run({
        ...s.config,
        build_id: a.other_build_id,
        model: a.other_model ?? s.config.model,
        options: { ...s.config.options, ...a.other_options },
      })
      return { scenario_id: a.scenario_id, ...compare(left, right) }
    }
    if (op === 'capture') return s.capture(a.surface)
    if (op === 'events') {
      const cursor = a.cursor ?? 0
      const events = s.log
        .filter((e) => e.cursor > cursor && (!a.kinds || a.kinds.includes(e.kind)))
        .slice(0, a.limit ?? 128)
      return {
        events,
        next: events.at(-1)?.cursor ?? s.cursor,
        dropped: Math.max(0, s.log[0].cursor - cursor - 1),
      }
    }
    if (op === 'reset') {
      const nextBuild = a.build_id ?? s.config.build_id
      if (!catalog.has(nextBuild)) refreshCatalog()
      check(catalog.has(nextBuild), 'missing_build')
      const nextCfg = {
        ...s.config,
        build_id: nextBuild,
        fixture: a.fixture ?? s.config.fixture,
        seed: a.seed ?? s.config.seed,
        options: a.options ? { ...s.config.options, ...a.options } : s.config.options,
      }
      const next = await new Home(nextCfg, s.owner, s.id).init()
      s.release()
      next.rev = s.rev + 1
      this.homes.set(s.id, next)
      return next.state()
    }
    let extra
    if (op === 'inject') {
      const [k, v] = Object.entries(a.change)[0]
      if (k === 'latency_ms') check(catalog.get(s.config.build_id).meta.rf_reports, 'unsupported_control')
      if (a.change.receiver)
        s.equipment[a.change.receiver].input = a.change.input === 'unknown' ? null : a.change.input
      else if (k === 'miss_next') s.miss = v
      else if (k === 'clock_mode') s.config.clock_mode = v
      else if (k === 'screen') {
        s.release()
        s.power(v)
      } else s.f.inject(faults.indexOf(k), +v)
      s.emit({ kind: 'inject', change: a.change })
      s.presented()
    } else if (op === 'advance') extra = s.advance(a)
    else if (op === 'input') extra = s.input(a.events, client)
    else throw Error('unknown_tool')
    s.rev++
    return { ...s.state(), ...extra }
  }
  disconnect(client) {
    for (const s of this.homes.values()) {
      if (s.owner === client) {
        s.release()
        this.homes.delete(s.id)
        this.sessionMeta.delete(s.id)
      } else s.release(client)
    }
  }
}
