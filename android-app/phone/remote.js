import css from './remote.css?inline';
import { escapeHtml as esc } from '../src/html_escape.js';
import { icon, artwork } from './icons.js';
import { RemoteEngineBase } from '../src/remote/engine_base.js';

const slots = {
  Home: 2,
  Menu: 5,
  Back: 6,
  DirectionUp: 7,
  VolumeUp: 10,
  DirectionLeft: 11,
  Select: 12,
  DirectionRight: 13,
  ChannelUp: 14,
  VolumeDown: 15,
  Replay: 16,
  DirectionDown: 17,
  SkipForward: 18,
  ChannelDown: 19,
  VolumeMute: 20,
  PreviousChannel: 24,
  Rewind: 25,
  Play: 26,
  Pause: 27,
  FastForward: 29,
};
const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class PhoneRemote {
  constructor(app) {
    this.app = app;
    this.store = app.demo
      ? new Map()
      : {
          get: (key) => localStorage.getItem(key),
          set: (key, value) => localStorage.setItem(key, value),
        };
    this.engine = new RemoteEngineBase(app.client);
    this.host = document.createElement('div');
    this.host.id = 'phone-remote';
    this.root = this.host.attachShadow({ mode: 'open' });
    this.root.innerHTML = '<style>' + css + '</style><main></main>';
    this.main = this.root.querySelector('main');
    document.body.append(this.host);
    this.main.addEventListener('click', (event) => {
      const btn = event.target.closest('button');
      if (!btn || btn.disabled || this.suppress) return;
      Promise.resolve()
        .then(this.actions[btn.dataset.action])
        .catch((e) => this.notice(e.message));
    });
    this.bindTouch();
    this.positions = new Map();
    this.page = 0;
    this.tab = 'activities';
    this.host.hidden = true;
  }

  async ready() {
    this.host.hidden = false;
    this.tab = 'activities';
    this.mapping = {};
    this.device = null;
    if (!this.app.activeHub || !this.app.isHubOnline || this.app.activitiesData.isOffline) {
      this.console(this.app.isNative ? 'hubs' : 'activity-remote');
      return;
    }
    const hub = this.app.activeHub.id;
    const slot = Number(this.store.get('phone-remote-slot:' + hub) || 0);
    this.slot = slot;
    this.show('home');
    // Keep an inaccessible or empty RF slot from blocking the local remote.
    if (slot)
      this.app.client
        .getRFMapping(slot)
        .then((mapping) => {
          if (this.app.activeHub?.id !== hub || slot !== this.slot) return;
          this.mapping = mapping || {};
          if (this.screen === 'remote') this.draw();
        })
        .catch(() => {});
  }

  get activities() {
    return this.app.activitiesData.activities.filter(
      (a) => !['-1', '0', '-1.0'].includes(a.id) && !/^power[ _-]*off$/i.test(a.name),
    );
  }
  get active() {
    return this.activities.find((a) => a.id === this.app.activitiesData.currentId);
  }
  get devices() {
    return this.app.inventory.devices.filter((d) => !d.hideInDevicesTab);
  }
  get target() {
    return this.device || this.active;
  }

  refresh() {
    if (this.host.hidden) return;
    this.updateConnection();
    if (!this.device && this.screen !== 'starting' && this.lastActive !== this.app.activitiesData.currentId) {
      this.show('home');
    }
  }
  updateConnection() {
    const toggle = this.main.querySelector('header .online, header .offline');
    if (!toggle) return;
    toggle.className = this.app.isHubOnline ? 'online' : 'offline';
    toggle.title = this.app.isHubOnline ? 'Connected' : 'Hub disconnected';
    toggle.setAttribute('aria-description', toggle.title);
    this.main.querySelector('.lost').hidden = this.app.isHubOnline;
  }
  show(screen) {
    this.screen = screen;
    this.draw();
  }
  back() {
    if (this.host.hidden) {
      this.ready();
      return;
    }
    if (this.screen === 'starting') return;
    if (this.screen === 'commands') {
      this.show('remote');
      return;
    }
    if (['settings', 'timer', 'about'].includes(this.screen)) {
      this.show('menu');
      return;
    }
    this.show('home');
  }
  notice(text) {
    this.main.querySelector('.notice')?.remove();
    const message = document.createElement('div');
    message.className = 'notice';
    message.role = 'status';
    message.textContent = text;
    this.main.append(message);
    setTimeout(() => message.remove(), 3300);
  }
  button(label, html, run, cls = '', attr = '') {
    const i = this.actions.push(run) - 1;
    return `<button class="${cls}" aria-label="${esc(label)}" data-action="${i}" ${run ? '' : 'disabled'} ${attr}>${html}</button>`;
  }
  switchHubs() {
    this.console(this.app.isNative ? 'hubs' : 'overview');
  }
  header(title, home = false, menu = false) {
    const back = this.button('Back', icon('left'), () => this.back());
    return (
      '<header>' +
      (home ? this.button('Menu', icon('menu'), () => this.show('menu')) : menu ? '<i></i>' : back) +
      '<span>' +
      esc(title) +
      '</span>' +
      (menu
        ? this.button('Close', icon('close'), () => this.back())
        : home
          ? this.button(
              'Switch Hubs',
              icon('wifi'),
              () => this.switchHubs(),
              this.app.isHubOnline ? 'online' : 'offline',
            )
          : '<i></i>') +
      '</header>'
    );
  }
  list(label, fn, cls = 'list') {
    return this.button(label, esc(label), fn, cls);
  }
  console(tab) {
    if (this.app.demo) return this.notice('Setup is unavailable in the demo.');
    this.host.hidden = true;
    this.app.switchTab(tab, false);
  }
  home() {
    const devices = this.tab === 'devices';
    const tabs = ['Activities', 'Devices']
      .map((label, i) =>
        this.button(
          label,
          label,
          () => {
            this.tab = i ? 'devices' : 'activities';
            this.draw();
          },
          label.toLowerCase(),
          'aria-pressed="' + (!!i === devices) + '"',
        ),
      )
      .join('');
    const rows = (devices ? this.devices : this.activities)
      .map((item) => {
        const on = !devices && this.active?.id === item.id;
        const open = () => {
          this.device = devices ? item : null;
          this.page = 0;
          if (devices || on) this.show('remote');
          else return this.transition(item);
        };
        return (
          '<div class="row' +
          (on ? ' running' : '') +
          '">' +
          this.button(
            on ? 'Power Off ' + item.name : item.name,
            on ? icon('power') : artwork(item.name),
            on ? () => this.transition(item, true) : open,
            on ? 'art on' : 'art',
            on ? '' : 'tabindex="-1" aria-hidden="true"',
          ) +
          this.button(
            item.name,
            '<span>' + esc(item.name) + (on ? '<small>Active</small>' : '') + '</span>' + icon('right'),
            open,
            'label',
          ) +
          '</div>'
        );
      })
      .join('');
    const edit = devices ? 'Edit Devices' : 'Edit Activities';
    return (
      this.header(this.app.activeHub?.name || 'Harmony Hub', true) +
      this.button(
        'Switch hubs while disconnected',
        'Hub disconnected · Switch hubs',
        () => this.switchHubs(),
        'lost',
      ) +
      '<div class="tabs">' +
      tabs +
      '</div><div class="scroll ' +
      this.tab +
      '">' +
      rows +
      '<div class="edit">' +
      this.button(edit, icon('edit') + edit, () => this.console(devices ? 'ir' : 'activities')) +
      '</div></div>'
    );
  }
  menu() {
    const act = this.active;
    const item = (label, fn, glyph) =>
      this.button(
        label,
        icon(glyph) + '<span>' + esc(label) + '</span>' + icon('right'),
        fn,
        glyph === 'power' ? 'danger' : '',
      );
    return (
      this.header('Menu', false, true) +
      '<div class="scroll">' +
      item(
        act ? 'Fix ' + act.name : 'Fix',
        () => {
          this.device = null;
          act ? this.show('fix') : this.console('control');
        },
        'help',
      ) +
      (act ? item('Power Off ' + act.name, () => this.transition(act, true), 'power') : '') +
      item('Switch Hubs', () => this.switchHubs(), 'wifi') +
      (act ? item('Sleep Timer', () => this.show('timer'), 'timer') : '') +
      item('Edit/Reset', () => this.console('activities'), 'edit') +
      item('Harmony Setup', () => this.console('overview'), 'devices') +
      item('Harmony Upgrade', () => this.console('system'), 'download') +
      (this.app.demo ? '' : item('App Settings', () => this.show('settings'), 'sliders')) +
      item('About', () => this.show('about'), 'info') +
      '</div>'
    );
  }
  async transition(act, off = false) {
    if (this.screen === 'starting') return;
    this.device = null;
    this.tab = 'activities';
    this.starting = act;
    this.off = off;
    this.show('starting');
    const app = this.app;
    try {
      if (off) await app.stopActivity();
      else await app.startActivity(act.id);
      const end = Date.now() + 35000;
      while (Date.now() < end) {
        const progress = app.wsProgress;
        if (progress?.total)
          this.main.style.setProperty(
            '--progress',
            Math.min(100, (100 * progress.step) / progress.total) + '%',
          );
        if (!app.activitiesData.isTransitioning && !progress && !app.actPollTimer) break;
        await wait(150);
      }
      if (
        app.activitiesData.isTransitioning ||
        app.wsProgress ||
        (off ? this.active : this.active?.id !== act.id)
      ) {
        throw Error('The hub hasn’t confirmed the change. Check the activity before retrying.');
      }
      this.page = 0;
      this.show(off ? 'home' : 'remote');
    } catch (e) {
      this.show('home');
      this.notice(e.message);
    } finally {
      this.main.style.removeProperty('--progress');
    }
  }

  prepare() {
    const scope = this.device ? 'device' : 'activity';
    const all = this.app.inventory.devices;
    this.scope = this.engine.getScopeDevices(scope, this.target, all);
    this.engine.deviceCommandsMap = this.app.deviceCommandsMap;
    const grid = this.engine.generateDefaultLayout(scope, this.target, all, this.app.deviceCommandsMap).grid;
    const mapped = this.mapping[this.device ? 'devices' : 'activities']?.[this.target.id] || {};
    this.keys = {};
    for (const [key, index] of Object.entries(slots)) {
      const assignment = mapped[key];
      if (!assignment) this.keys[key] = grid[index];
      else if (
        assignment.action === 'device_cmd' &&
        assignment.command &&
        all.some((d) => d.id === String(assignment.deviceId))
      )
        this.keys[key] = assignment;
    }
    const nav = this.scope.find((d) => d.id === String(this.keys.Select?.deviceId));
    if (nav) {
      for (const key of ['Home', 'PageUp', 'PageDown']) {
        const match = this.engine.findBestCmd([nav], [key]);
        if (match && !mapped[key]) this.keys[key] = match;
      }
    }
    this.favKey = JSON.stringify(['phone-remote', this.app.activeHub.id, scope, this.target.id]);
    this.favs = new Set(JSON.parse(this.store.get(this.favKey) || '[]'));
  }
  async send(cmd) {
    if (!cmd) return;
    if (!this.app.isHubOnline) return this.notice('Hub disconnected');
    if (!this.app.demo) this.engine.triggerHaptic();
    try {
      const result = await this.app.client.sendCommand(cmd.deviceId, cmd.command, 'tap', {
        live: true,
        transport: cmd.transport,
        commandId: cmd.commandId,
      });
      if (result?.error || result?.ok === false) throw Error(result.error || 'Command failed');
    } catch (e) {
      this.notice(e.message);
    }
  }
  key(key, html, cls = '') {
    const cmd = this.keys[key];
    return this.button(key, html, cmd ? () => this.send(cmd) : null, cls, 'data-key="' + key + '"');
  }
  controls() {
    const key = (...args) => this.key(...args);
    const wheel =
      ['up', 'left', 'right', 'down']
        .map((d) => key('Direction' + d[0].toUpperCase() + d.slice(1), icon(d), d))
        .join('') + key('Select', 'OK', 'ok');
    const side =
      key('PageUp', icon('up') + 'PAGE') + key('PageDown', 'PAGE' + icon('down')) + key('Back', icon('back'));
    const media = [
      ['VolumeUp', 'louder'],
      ['Play', 'play'],
      ['Pause', 'pause'],
      ['ChannelUp', 'up'],
      ['VolumeDown', 'softer'],
      ['Rewind', 'rewind'],
      ['FastForward', 'forward'],
      ['ChannelDown', 'down'],
      ['VolumeMute', 'mute'],
      ['Replay', 'previous'],
      ['SkipForward', 'next'],
      ['PreviousChannel', 'back'],
    ];
    const transport =
      media.map(([k, i]) => key(k, icon(i) + (k.includes('Channel') ? 'CH' : ''))).join('') +
      key('Select', 'Select');
    const dots = ['Navigation', 'Playback']
      .map((name, i) =>
        this.button(
          name,
          '<b></b>' + name,
          () => this.flip(i),
          '',
          'aria-pressed="' + (i === this.page) + '"',
        ),
      )
      .join('');
    return (
      '<div class="stage"><div class="pages ' +
      (this.page ? 'second' : '') +
      '"><div class="pad"><div class="wheel">' +
      wheel +
      '</div><div class="side">' +
      side +
      '</div></div><div class="transport">' +
      transport +
      '</div></div></div>' +
      '<div class="dots">' +
      dots +
      '</div><div class="shortcuts">' +
      key('Home', icon('home') + 'Home') +
      key('Menu', icon('menu') + 'Menu') +
      key('Back', icon('back') + 'Back') +
      this.button('All commands', icon('devices') + 'More', () => this.show('commands')) +
      '</div>'
    );
  }
  flip(i) {
    this.page = i;
    this.main.querySelector('.pages')?.classList.toggle('second', !!i);
    this.main
      .querySelectorAll('.dots button')
      .forEach((b, n) => b.setAttribute('aria-pressed', String(i === n)));
    this.main.querySelectorAll('.pages > div').forEach((p, n) => (p.inert = n !== i));
  }
  commands() {
    const fix = this.screen === 'fix';
    const fav = this.screen === 'favorites';
    let html = '';
    for (const d of this.scope) {
      const inputs =
        this.target.startSequence
          ?.filter((s) => s.deviceId === d.id && /^(input|hdmi|source|av$|i\d)/i.test(s.command))
          .map((s) => s.command) || [];
      let rows = '';
      for (const c of d.commands) {
        const id = JSON.stringify([d.id, c.name, c.transport]);
        const selected = this.favs.has(id);
        if (fav && !selected) continue;
        if (fix && !inputs.includes(c.name) && !/^(power(toggle|on)?|standby)$/i.test(c.name)) continue;
        const cmd = {
          deviceId: d.id,
          command: c.name,
          transport: c.transport,
          commandId: c.transport ? c.id : undefined,
        };
        const title =
          fix && /^powertoggle$/i.test(c.name)
            ? 'Power'
            : c.name.replace(/^InputHdmi/i, 'HDMI ').replace(/([a-z])([A-Z0-9])/g, '$1 $2');
        rows += this.list(title, () => this.send(cmd), 'primary');
        if (!fix && !fav)
          rows += this.button(
            (selected ? 'Unpin ' : 'Pin ') + c.name,
            icon('star'),
            () => {
              const scroll = this.main.querySelector('.scroll').scrollTop;
              this.query = this.main.querySelector('input').value;
              if (selected) this.favs.delete(id);
              else this.favs.add(id);
              this.store.set(this.favKey, JSON.stringify([...this.favs]));
              this.draw();
              this.main.querySelector('.scroll').scrollTop = scroll;
            },
            selected ? 'chosen' : '',
            'aria-pressed="' + selected + '"',
          );
      }
      if (rows)
        html +=
          '<section class="group"><div>' +
          esc(d.name) +
          '</div><section class="keys ' +
          (!fix && !fav ? 'pin' : '') +
          '">' +
          rows +
          '</section></section>';
    }
    const hint = fix
      ? '<div class="intro">Choose a device’s power or input command to get it back in sync.</div>'
      : '';
    return (
      (this.screen === 'commands'
        ? '<div class="search"><input type="search" placeholder="Search commands" aria-label="Search commands"></div>'
        : '') +
      '<div class="scroll">' +
      hint +
      (html ||
        '<div class="intro">' +
          (fav ? 'Tap the star beside a command to save it here.' : 'No matching commands for this remote.') +
          '</div>') +
      (fav ? this.list('Edit Favorites', () => this.show('commands'), 'primary') : '') +
      '</div>'
    );
  }
  remote() {
    this.prepare();
    const footer = [
      ['fix', 'help'],
      ['gesture', 'touch'],
      ['favorites', 'star'],
      ['remote', 'controls'],
    ]
      .map(([screen, glyph]) =>
        this.button(
          screen,
          icon(glyph) + { fix: 'Fix', gesture: 'Gestures', favorites: 'Favorites', remote: 'Remote' }[screen],
          () => this.show(screen),
          this.screen === screen ? 'selected' : '',
          'aria-pressed="' + (this.screen === screen) + '"',
        ),
      )
      .join('');
    const body =
      this.screen === 'remote'
        ? this.controls()
        : this.screen === 'gesture'
          ? '<div class="center gesture">' +
            icon('touch') +
            '<div>Swipe to navigate<br>Tap to select</div></div>'
          : this.commands();
    return this.header(this.target.name) + body + '<footer>' + footer + '</footer>';
  }
  bindTouch() {
    const el = this.main;
    let start, timer;
    const clear = () => {
      clearTimeout(timer);
      start = null;
    };
    el.addEventListener('pointerdown', (e) => {
      clear();
      this.suppress = false;
      if (!e.isPrimary) return;
      start = {
        x: e.clientX,
        y: e.clientY,
        id: e.pointerId,
        area: e.target.closest('.pages,.center.gesture,.home .scroll'),
      };
      const k = e.target.closest('[data-key]')?.dataset.key;
      if (this.keys?.[k] && /^(Direction|VolumeUp|VolumeDown|Channel)/.test(k)) {
        const point = start;
        const repeat = async () => {
          if (start !== point || point.moved) return;
          this.suppress = true;
          await this.send(this.keys[k]);
          if (start === point && !point.moved) timer = setTimeout(repeat, 150);
        };
        timer = setTimeout(repeat, 420);
      }
    });
    el.addEventListener('pointermove', (e) => {
      if (start && Math.hypot(e.clientX - start.x, e.clientY - start.y) > 12) {
        clearTimeout(timer);
        this.suppress = true;
        start.moved = true;
      }
    });
    el.addEventListener('pointerup', (e) => {
      if (!start || e.pointerId !== start.id) return;
      const { x, y, area, moved } = start;
      clear();
      if (!area) return;
      const dx = e.clientX - x,
        dy = e.clientY - y;
      if (area.matches('.center.gesture')) {
        const dir = Math.abs(dx) > Math.abs(dy) ? (dx > 0 ? 'Right' : 'Left') : dy > 0 ? 'Down' : 'Up';
        this.send(this.keys[moved ? 'Direction' + dir : 'Select']);
      } else if (Math.abs(dx) > 38 && Math.abs(dx) > Math.abs(dy) * 1.3) {
        this.suppress = true;
        if (area.matches('.pages')) this.flip(dx < 0 ? 1 : 0);
        else {
          this.tab = dx < 0 ? 'devices' : 'activities';
          this.draw();
        }
      }
    });
    el.addEventListener('pointercancel', clear);
    window.addEventListener('blur', clear);
    document.addEventListener('visibilitychange', clear);
    this.clearTouch = clear;
  }
  draw() {
    this.clearTouch();
    this.actions = [];
    const app = this.app;
    if (['remote', 'gesture', 'favorites', 'commands', 'fix'].includes(this.screen) && !this.target)
      this.screen = 'home';
    let html;
    switch (this.screen) {
      case 'home':
        html = this.home();
        break;
      case 'menu':
        html = this.menu();
        break;
      case 'starting':
        html =
          '<div class="center start">' +
          esc(this.starting.name) +
          '<div>' +
          (this.off ? 'Powering Off' : 'Starting') +
          '<figure>' +
          artwork(this.starting.name) +
          '</figure></div></div>';
        break;
      case 'settings':
        html =
          this.header('App Settings') +
          '<div class="scroll"><div class="intro">Use button assignments from a paired remote, or let the app match device commands.</div>' +
          [0, 1, 2, 3, 4, 5, 6]
            .map((n) =>
              this.list((n === this.slot ? '✓  ' : '') + (n ? 'Remote slot ' + n : 'Automatic'), () => {
                this.store.set('phone-remote-slot:' + app.activeHub.id, String(n));
                return this.ready();
              }),
            )
            .join('') +
          this.list('Harmony-NG console', () => this.console('overview')) +
          '</div>';
        break;
      case 'about':
        html =
          this.header('About') +
          '<div class="intro">Harmony-NG<br><br>Connect to a Harmony NG hub on your local network.</div>';
        break;
      case 'timer':
        html =
          this.header('Sleep Timer') +
          '<div class="scroll">' +
          [15, 30, 45, 60, 90, 120, 0]
            .map((n) =>
              this.list(n ? n + ' minutes' : 'Cancel Timer', async () => {
                await app.client.setSleepTimer(n);
                this.show('home');
                this.notice(n ? 'Sleep timer set' : 'Sleep timer cancelled');
              }),
            )
            .join('') +
          '</div>';
        break;
      default:
        html = this.remote();
    }
    const oldList = this.main.querySelector('.scroll[data-position]');
    if (oldList) this.positions.set(oldList.dataset.position, oldList.scrollTop);
    this.main.className = this.screen;
    this.main.innerHTML = html;
    if (this.screen === 'home') {
      const list = this.main.querySelector('.scroll');
      list.dataset.position = JSON.stringify([app.activeHub?.id, this.tab]);
      list.scrollTop = this.positions.get(list.dataset.position) || 0;
      this.updateConnection();
    }
    if (this.screen === 'commands') {
      const search = this.main.querySelector('input');
      const list = this.main.querySelector('.scroll');
      const empty = document.createElement('div');
      empty.className = 'intro';
      empty.textContent = 'No matching commands';
      empty.hidden = true;
      list.append(empty);
      search.oninput = () => {
        const term = search.value.trim().toLowerCase();
        let found = false;
        list.querySelectorAll('.group').forEach((group) => {
          let visible = false;
          const device = group.firstElementChild.textContent.toLowerCase();
          group.querySelectorAll('.primary').forEach((key) => {
            const match = (device + ' ' + key.textContent.toLowerCase()).includes(term);
            key.hidden = key.nextElementSibling.hidden = !match;
            if (match) visible = true;
          });
          group.hidden = !visible;
          if (visible) found = true;
        });
        empty.hidden = found || !term;
        list.scrollTop = 0;
      };
      search.value = this.query || '';
      if (search.value) search.oninput();
    } else this.query = '';
    if (this.screen === 'remote') this.flip(this.page);
    this.lastActive = app.activitiesData.currentId;
  }
}
