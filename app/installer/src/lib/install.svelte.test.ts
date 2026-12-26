import type { FoundHub } from './backend';
import { fakeBackend, LIVING_ROOM, READY, STOCK_HUB, step, uncutStep } from '../test/fake-backend';
import { Install, LOG_LINES } from './install.svelte';

async function started(backend = fakeBackend()): Promise<Install> {
  const install = new Install(backend);
  await install.load();
  await install.start();
  return install;
}

describe('Install', () => {
  it('uses the script found next to the app and starts it', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    expect(backend.start).toHaveBeenCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
    expect(install.screen).toBe('run');
  });

  it('cannot start without a script or without a usable Python', async () => {
    const noScript = new Install(fakeBackend({ ...READY, script: null }));
    await noScript.load();
    expect(noScript.canStart).toBe(false);
    expect(noScript.scriptPicked).toBe(false);
    await noScript.chooseScript();
    expect(noScript.script).toBe('/picked/install_hub.py');
    expect(noScript.scriptPicked).toBe(true);
    expect(noScript.canStart).toBe(true);

    const tooOld = fakeBackend({ ...READY, python: { status: 'too_old', version: '3.12' } });
    const install = new Install(tooOld);
    await install.load();
    expect(install.canStart).toBe(false);
    await install.start();
    expect(tooOld.start).not.toHaveBeenCalled();
  });

  it('looks for the Hubs on the network once it has the script and Python', async () => {
    const backend = fakeBackend(READY, [LIVING_ROOM, STOCK_HUB]);
    const install = new Install(backend);
    expect(install.hubs).toBeNull();
    await install.load();
    await vi.waitFor(() => expect(install.hubs).toEqual([LIVING_ROOM, STOCK_HUB]));
    expect(install.searching).toBe(false);
    expect(backend.discover).toHaveBeenCalledExactlyOnceWith(READY.script);

    const noScript = fakeBackend({ ...READY, script: null });
    const picked = new Install(noScript);
    await picked.load();
    expect(noScript.discover).not.toHaveBeenCalled();
    await picked.chooseScript();
    expect(noScript.discover).toHaveBeenCalledExactlyOnceWith('/picked/install_hub.py');

    const noPython = fakeBackend({ ...READY, python: { status: 'missing' } });
    await new Install(noPython).load();
    expect(noPython.discover).not.toHaveBeenCalled();
  });

  it('finds no Hub when the search fails, so the install starts as before', async () => {
    const backend = fakeBackend();
    backend.discover.mockRejectedValueOnce({ code: 'spawn', detail: 'no Python' });
    const install = new Install(backend);
    await install.load();
    await vi.waitFor(() => expect(install.hubs).toEqual([]));
    expect(install.searching).toBe(false);
    expect(install.canStart).toBe(true);
  });

  it('shows the latest search, not an earlier one that ends after it', async () => {
    const backend = fakeBackend();
    const ends: ((hubs: FoundHub[]) => void)[] = [];
    backend.discover.mockImplementation(() => new Promise((resolve) => ends.push(resolve)));
    const install = new Install(backend);
    await install.load();
    expect(install.searching).toBe(true);
    void install.discover();
    ends[1]([STOCK_HUB]);
    await vi.waitFor(() => expect(install.hubs).toEqual([STOCK_HUB]));
    expect(install.searching).toBe(false);
    ends[0]([LIVING_ROOM]);
    await Promise.resolve();
    await Promise.resolve();
    expect(install.hubs).toEqual([STOCK_HUB]);
  });

  it('starts at the address of a Hub found on the network', async () => {
    const backend = fakeBackend();
    const install = new Install(backend);
    await install.load();
    await install.start(LIVING_ROOM.address);
    expect(backend.start).toHaveBeenCalledWith(
      READY.script,
      {
        device: 'hub',
        hubIp: LIVING_ROOM.address,
        startFresh: false,
        skipBackup: false,
        ubootNg: false,
      },
      expect.any(Function),
    );
  });

  it('keeps the picked script when the user closes the dialog', async () => {
    const backend = fakeBackend();
    backend.pickScript.mockResolvedValueOnce(null);
    const install = new Install(backend);
    await install.load();
    await install.chooseScript();
    expect(install.script).toBe(READY.script);
  });

  it('follows each step, with a percentage only while it progresses', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const message = { message: 'Taken before: /b', key: 'backup.earlier', params: { path: '/b' } };
    backend.emit({
      kind: 'event',
      event: { type: 'step', id: 'backup', status: 'progress', ...message, percent: 40 },
    });
    // The message is kept with its key, translated where it shows.
    expect(install.steps.find((s) => s.id === 'backup')).toEqual({
      id: 'backup',
      state: 'running',
      text: message,
      percent: 40,
      measure: null,
      uncut: false,
      skippable: false,
    });
    backend.emit(step('backup', 'done'));
    backend.emit(step('wifi', 'skipped'));
    const states = Object.fromEntries(install.steps.map((s) => [s.id, s.state]));
    expect(states).toMatchObject({ backup: 'done', wifi: 'skipped', root: 'waiting' });
    expect(install.steps.find((s) => s.id === 'backup')?.percent).toBeNull();
    expect(install.finishedSteps).toBe(2);
  });

  it('keeps a step’s counts while it progresses, stamped with the window’s clock', async () => {
    const backend = fakeBackend();
    const install = new Install(backend, () => 5000);
    await install.load();
    await install.start();
    const counts = { done_bytes: 10, total_bytes: 100, percent: 10 };
    backend.emit({
      kind: 'event',
      event: { type: 'step', id: 'backup', status: 'progress', message: 'm', ...counts },
    });
    expect(install.steps.find((s) => s.id === 'backup')?.measure).toEqual({
      kind: 'transfer',
      done: 10,
      total: 100,
      samples: [{ time: 5000, done: 10 }],
      movedAt: 5000,
    });
    backend.emit(step('backup', 'done'));
    expect(install.steps.find((s) => s.id === 'backup')?.measure).toBeNull();
  });

  it('knows when the Hub is being written', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('wifi', 'start'));
    expect(install.writingHub).toBe(false);
    // Rooting writes the Wi-Fi settings and the root access, and may flash the firmware.
    backend.emit(step('root', 'start'));
    expect(install.writingHub).toBe(true);
    backend.emit(step('root', 'done'));
    backend.emit(step('backup', 'progress', 10));
    expect(install.writingHub).toBe(false);
    backend.emit(step('deploy', 'start'));
    expect(install.writingHub).toBe(true);
    backend.emit(step('deploy', 'done'));
    backend.emit(step('kernel6', 'progress', 5));
    expect(install.writingHub).toBe(true);
    backend.emit(step('kernel6', 'skipped'));
    expect(install.writingHub).toBe(false);
  });

  it('knows when a part a stop must not cut runs, and asks before a stop then', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('kernel6', 'start'));
    expect(install.uncut).toBe(false);
    backend.emit(uncutStep('kernel6'));
    expect(install.uncut).toBe(true);
    install.requestStop();
    expect(install.confirmingStop).toBe(true);
    expect(backend.cancel).not.toHaveBeenCalled();
    install.keepInstalling();
    // The step's next event ends the part.
    backend.emit(step('kernel6', 'progress'));
    expect(install.uncut).toBe(false);
    backend.emit(uncutStep('kernel6'));
    backend.emit(step('kernel6', 'done'));
    expect(install.uncut).toBe(false);
  });

  it('cancels at once unless the Hub is being written', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    install.requestStop();
    expect(backend.cancel).toHaveBeenCalledTimes(1);
    expect(install.confirmingStop).toBe(false);

    backend.emit(step('deploy', 'start'));
    install.requestStop();
    expect(install.confirmingStop).toBe(true);
    expect(backend.cancel).toHaveBeenCalledTimes(1);
    install.keepInstalling();
    expect(install.confirmingStop).toBe(false);
    install.requestStop();
    await install.stop();
    expect(backend.cancel).toHaveBeenCalledTimes(2);
    expect(backend.quit).not.toHaveBeenCalled();
  });

  it('closes the app when the window is closed, asking first while the Hub is written', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('deploy', 'progress', 50));
    install.requestClose();
    expect(install.confirmingStop).toBe(true);
    expect(backend.quit).not.toHaveBeenCalled();
    await install.stop();
    expect(backend.quit).toHaveBeenCalledTimes(1);
    expect(backend.cancel).not.toHaveBeenCalled();

    const idle = fakeBackend();
    const other = await started(idle);
    other.requestClose();
    expect(idle.quit).toHaveBeenCalledTimes(1);
  });

  it('forgets a close request when the run ends before the dialog is answered', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('deploy', 'start'));
    install.requestClose();
    backend.emit({ kind: 'failure', code: 'no_result', detail: 'exited' });
    expect(install.confirmingStop).toBe(false);
    await install.start();
    install.requestStop();
    expect(backend.cancel).toHaveBeenCalledOnce();
    expect(backend.quit).not.toHaveBeenCalled();
  });

  it('asks before cancelling a prompt while the Hub is being written', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('deploy', 'start'));
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'icons', kind: 'confirm', label: 'Icons?' },
    });
    await install.reply({ id: 'icons', cancel: true });
    expect(install.confirmingStop).toBe(true);
    expect(backend.answer).not.toHaveBeenCalled();
    install.keepInstalling();
    expect(install.prompt?.id).toBe('icons');

    await install.reply({ id: 'icons', cancel: true });
    await install.stop();
    expect(backend.answer).toHaveBeenCalledWith({ id: 'icons', cancel: true });
    expect(backend.cancel).not.toHaveBeenCalled();
  });

  it('cancels a prompt at once while nothing is being written', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'method', kind: 'choice', label: 'How?', choices: [] },
    });
    await install.reply({ id: 'method', cancel: true });
    expect(install.confirmingStop).toBe(false);
    expect(backend.answer).toHaveBeenCalledWith({ id: 'method', cancel: true });
  });

  it('names the Hub a failed or cancelled result named when it runs again', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const error = { step: 'backup' as const, code: 'backup_failed', message: 'No space' };
    // As install_hub.py names it once the address is known: without a web UI.
    const hub = { address: '192.0.2.10' };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'failed', hub, error } });
    expect(install.hubAddress).toBe('192.0.2.10');
    await install.start();
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: '192.0.2.10', startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
    // A stop in kernel6 names the Hub as well.
    install.forgetHub();
    const stopped = { address: '192.0.2.20' };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'cancelled', hub: stopped } });
    await install.start();
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: '192.0.2.20', startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('forgets the Hub when asked, so the next run asks for it again', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const error = { step: 'root' as const, code: 'no_ssh', message: 'No SSH at 10.0.0.99' };
    const hub = { address: '10.0.0.99' };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'failed', hub, error } });
    install.forgetHub();
    expect(install.hubAddress).toBeNull();
    await install.start();
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('runs again without naming a Hub when no result named one', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const error = { step: 'root' as const, code: 'root_failed', message: 'No answer' };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'failed', error } });
    await install.start();
    expect(backend.start).toHaveBeenLastCalledWith(
      READY.script,
      { device: 'hub', hubIp: null, startFresh: false, skipBackup: false, ubootNg: false },
      expect.any(Function),
    );
  });

  it('keeps what the installer said when it stopped, until the next run', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const error = {
      step: 'kernel6' as const,
      code: 'interrupted',
      message: 'Interrupted.',
      hint: 'Do not restart the Hub.',
    };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'cancelled', error } });
    expect(install.screen).toBe('start');
    expect(install.stopReason).toEqual(error);
    await install.start();
    expect(install.stopReason).toBeNull();
  });

  it('keeping on after a close request makes Cancel cancel again', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('deploy', 'start'));
    install.requestClose();
    install.keepInstalling();
    install.requestStop();
    await install.stop();
    expect(backend.cancel).toHaveBeenCalledTimes(1);
    expect(backend.quit).not.toHaveBeenCalled();
  });

  it('shows a prompt until it is answered, and keeps it when the answer fails', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'wifi_ssid', kind: 'text', label: 'Network' },
    });
    expect(install.prompt?.id).toBe('wifi_ssid');
    backend.answer.mockRejectedValueOnce({ code: 'reply', detail: 'no prompt' });
    await install.reply({ id: 'wifi_ssid', value: 'Home' });
    expect(install.prompt?.id).toBe('wifi_ssid');
    expect(install.promptError).toEqual({ code: 'reply', detail: 'no prompt' });
    await install.reply({ id: 'wifi_ssid', value: 'Home' });
    expect(install.prompt).toBeNull();
    expect(install.promptError).toBeNull();
  });

  it('keeps a prompt that comes before the previous answer call returns', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const prompt = (id: string) =>
      ({ kind: 'event', event: { type: 'prompt', id, kind: 'text', label: id } }) as const;
    backend.emit(prompt('wifi_ssid'));
    backend.answer.mockImplementationOnce(async () => backend.emit(prompt('wifi_password')));
    await install.reply({ id: 'wifi_ssid', value: 'Home' });
    expect(install.prompt?.id).toBe('wifi_password');
  });

  it('ends on the done screen with the result', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit({
      kind: 'event',
      event: { type: 'result', status: 'ok', hub: { address: 'h', web_ui: 'http://h/app/' } },
    });
    expect(install.screen).toBe('done');
    await install.openWebUi();
    expect(backend.openUrl).toHaveBeenCalledWith('http://h/app/');
  });

  it('keeps a remote’s missing way back and its link speed for the done screen', async () => {
    const backend = fakeBackend();
    const install = new Install(backend);
    await install.load();
    await install.startRemote();
    const speed = { up_kbps: 180, down_kbps: 900, slow: true };
    backend.emit({
      kind: 'event',
      event: {
        type: 'result',
        status: 'ok',
        remote: { address: '192.168.2.1', paired: false },
        rollback: 'none',
        speed,
      },
    });
    expect(install.screen).toBe('done');
    expect(install.result).toMatchObject({ rollback: 'none', speed });
  });

  it('ends on the failed screen with the step error or the runner failure', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    const error = { step: 'root' as const, code: 'usb', message: 'No answer', hint: 'Replug' };
    backend.emit({ kind: 'event', event: { type: 'result', status: 'failed', error } });
    expect(install.screen).toBe('failed');
    expect(install.failure).toEqual({ kind: 'step', error });

    await install.start();
    expect(install.failure).toBeNull();
    backend.emit({ kind: 'failure', code: 'invalid_line', detail: 'invalid line: x' });
    expect(install.screen).toBe('failed');
    expect(install.failure).toEqual({
      kind: 'runner',
      code: 'invalid_line',
      detail: 'invalid line: x',
    });
  });

  it('goes back to the start screen when the run is stopped or cancelled', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'deploy', kind: 'confirm', label: 'Go?' },
    });
    install.requestStop();
    backend.emit({ kind: 'stopped' });
    expect(install.screen).toBe('start');
    expect(install.stopped).toBe(true);
    expect(install.prompt).toBeNull();

    await install.start();
    expect(install.stopped).toBe(false);
    backend.emit({ kind: 'event', event: { type: 'result', status: 'cancelled' } });
    expect(install.screen).toBe('start');
    expect(install.stopped).toBe(true);
  });

  it('says a stop is under way until the run ends, however it was asked for', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    expect(install.stopping).toBeNull();
    install.requestStop();
    expect(install.stopping).toBe('cancel');
    backend.emit({ kind: 'event', event: { type: 'result', status: 'cancelled' } });
    expect(install.stopping).toBeNull();

    await install.start();
    install.requestClose();
    expect(install.stopping).toBe('quit');
    expect(backend.quit).toHaveBeenCalledOnce();
    backend.emit({ kind: 'stopped' });
    expect(install.stopping).toBeNull();

    // A cancelled tool question stops the tool too.
    await install.start();
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'tool_confirm', kind: 'confirm', label: 'Go on?' },
    });
    await install.reply({ id: 'tool_confirm', cancel: true });
    expect(install.stopping).toBe('cancel');
    // A new run starts with no stop under way.
    await install.start();
    expect(install.stopping).toBeNull();
  });

  it('stops at once on Windows, unless the stop cancels the open prompt', async () => {
    expect((await started()).stopKills).toBe(false);

    const backend = fakeBackend({ ...READY, stop_mode: 'kill' });
    const install = await started(backend);
    expect(install.stopKills).toBe(true);
    install.requestStop();
    expect(install.stoppingAtOnce).toBe(true);

    await install.start();
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'tool_confirm', kind: 'confirm', label: 'Go on?' },
    });
    expect(install.stopKills).toBe(false);
    await install.reply({ id: 'tool_confirm', cancel: true });
    // The prompt is gone once answered, but this stop still lets the installer end on its own.
    expect(install.stopping).toBe('cancel');
    expect(install.stoppingAtOnce).toBe(false);
  });

  it('shows no prompt that comes after a stop', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    install.requestStop();
    backend.emit({
      kind: 'event',
      event: { type: 'prompt', id: 'hub_ip', kind: 'text', label: 'Address' },
    });
    expect(install.prompt).toBeNull();
  });

  it('starts again from waiting steps, and keeps the first outputs of the new run', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    backend.emit(step('detect', 'done'));
    backend.emit(step('root', 'failed'));
    backend.start.mockImplementationOnce(async (_script, _options, handler) => {
      handler(step('detect', 'skipped'));
    });
    await install.start();
    expect(install.steps.find((s) => s.id === 'detect')?.state).toBe('skipped');
    expect(install.steps.find((s) => s.id === 'root')?.state).toBe('waiting');
  });

  it('reports a start that fails on the start screen', async () => {
    const backend = fakeBackend();
    backend.start.mockRejectedValueOnce({ code: 'spawn', detail: 'denied' });
    const install = await started(backend);
    expect(install.screen).toBe('start');
    expect(install.startError).toEqual({ code: 'spawn', detail: 'denied' });
    expect(install.starting).toBe(false);
  });

  it('keeps the last log lines of the run, stamped when they arrive', async () => {
    const backend = fakeBackend();
    let now = 1000;
    const install = new Install(backend, () => now++);
    await install.load();
    await install.start();
    for (let index = 0; index < LOG_LINES + 2; index++) {
      backend.emit({
        kind: 'event',
        event: { type: 'log', level: 'debug', source: 'hub', message: String(index) },
      });
    }
    expect(install.log).toHaveLength(LOG_LINES);
    expect(install.log[0]).toMatchObject({
      message: '2',
      level: 'debug',
      source: 'hub',
      time: 1002,
    });
    expect(install.log.at(-1)?.message).toBe(String(LOG_LINES + 1));
    expect(new Set(install.log.map((entry) => entry.id)).size).toBe(LOG_LINES);
    await install.start();
    expect(install.log).toEqual([]);
  });

  it('exports the log where the user picks', async () => {
    const backend = fakeBackend();
    const install = await started(backend);
    expect(await install.exportLog('install.log')).toBe('/home/user/install.log');
    expect(backend.exportLog).toHaveBeenCalledWith('/home/user/install.log', []);
    backend.pickLogPath.mockResolvedValueOnce(null);
    expect(await install.exportLog('install.log')).toBeNull();
    expect(backend.exportLog).toHaveBeenCalledTimes(1);
  });

  describe('a remote', () => {
    async function remote(backend = fakeBackend()): Promise<Install> {
      const install = new Install(backend);
      await install.load();
      install.showRemote();
      await install.startRemote();
      return install;
    }

    const failed = {
      kind: 'event',
      event: {
        type: 'result',
        status: 'failed',
        error: { step: 'detect', code: 'no_remote', message: 'No remote', hint: 'Plug it in' },
      },
    } as const;

    it('runs install_remote.py through the window’s script, with the remote’s steps', async () => {
      const backend = fakeBackend();
      const install = await remote(backend);
      expect(backend.start).toHaveBeenCalledWith(
        READY.script,
        { device: 'remote', skipBackup: false },
        expect.any(Function),
      );
      expect(install.device).toBe('remote');
      expect(install.steps.map((s) => s.id)).not.toContain('wifi');
      backend.emit(step('kernel6', 'start'));
      expect(install.writingHub).toBe(true);
    });

    it('retries the remote after a failure, and a Hub run is the Hub’s again', async () => {
      const backend = fakeBackend();
      const install = await remote(backend);
      backend.emit(failed);
      expect(install.screen).toBe('failed');
      await install.retry();
      expect(backend.start).toHaveBeenLastCalledWith(
        READY.script,
        { device: 'remote', skipBackup: false },
        expect.any(Function),
      );
      await install.start();
      expect(install.device).toBe('hub');
      expect(install.steps.map((s) => s.id)).toContain('wifi');
    });

    it('goes back to the remote screen when stopped or when it cannot start', async () => {
      const backend = fakeBackend();
      const install = await remote(backend);
      backend.emit({ kind: 'stopped' });
      expect([install.screen, install.stopped]).toEqual(['remote', true]);
      backend.start.mockRejectedValueOnce({ code: 'busy' });
      await install.startRemote();
      expect([install.screen, install.startError]).toEqual(['remote', { code: 'busy' }]);
      install.showStart();
      expect([install.screen, install.device, install.stopped, install.startError]).toEqual([
        'start',
        'hub',
        false,
        null,
      ]);
    });

    it('keeps the Hub’s address for the Hub', async () => {
      const backend = fakeBackend();
      const install = await started(backend);
      backend.emit({
        kind: 'event',
        event: { type: 'result', status: 'cancelled', hub: { address: '192.0.2.10' } },
      });
      install.showRemote();
      await install.startRemote();
      backend.emit({
        kind: 'event',
        event: {
          type: 'result',
          status: 'ok',
          remote: { address: '192.168.2.1', version: '4.1.0', paired: true },
        },
      });
      expect(install.hubAddress).toBe('192.0.2.10');
    });
  });

  describe('a Hub on USB, for the cable screen', () => {
    async function hubRun(key: string, params?: Record<string, string>) {
      const backend = fakeBackend();
      const install = await started(backend);
      backend.emit({
        kind: 'event',
        event: { type: 'step', id: 'detect', status: 'done', message: 'm', key, params },
      });
      backend.emit({
        kind: 'event',
        event: {
          type: 'result',
          status: 'ok',
          hub: { address: '192.0.2.1', web_ui: 'http://x/app/' },
        },
      });
      await install.showRemote();
      return install;
    }

    it('after a Hub installed over USB', async () => {
      expect((await hubRun('detect.usb')).hubOnUsb).toBe(true);
      expect((await hubRun('detect.usb_ng', { ip: '192.168.7.1' })).hubOnUsb).toBe(true);
      expect((await hubRun('detect.ssh_system', { ip: '192.168.7.1' })).hubOnUsb).toBe(true);
    });

    it('not after a Hub installed over the network, unless one is seen on USB', async () => {
      expect((await hubRun('detect.ssh_system', { ip: '192.0.2.1' })).hubOnUsb).toBe(false);
      expect((await hubRun('detect.lan', { ip: '192.0.2.1' })).hubOnUsb).toBe(false);
      const backend = fakeBackend();
      backend.usbState.mockResolvedValueOnce(true);
      const install = new Install(backend);
      await install.load();
      await install.showRemote();
      expect([install.hubOnUsb, backend.usbState.mock.calls]).toEqual([true, [[READY.script]]]);
      backend.usbState.mockRejectedValueOnce(new Error('no python'));
      await install.showRemote();
      expect(install.hubOnUsb).toBe(false);
    });

    it('a remote run does not count as a Hub on USB', async () => {
      const backend = fakeBackend();
      const install = new Install(backend);
      await install.load();
      await install.showRemote();
      await install.startRemote();
      backend.emit({
        kind: 'event',
        event: { type: 'step', id: 'detect', status: 'done', message: 'm', key: 'detect.usb' },
      });
      await install.showRemote();
      expect(install.hubOnUsb).toBe(false);
    });
  });

  describe('a Hub in USB recovery', () => {
    async function recovery(backend = fakeBackend()): Promise<Install> {
      const install = new Install(backend);
      await install.load();
      install.showRecovery();
      await install.startRecovery();
      return install;
    }

    it('repairs with the steps that find, write and start the Hub', async () => {
      const backend = fakeBackend();
      const install = await recovery(backend);
      expect(backend.start).toHaveBeenCalledWith(
        READY.script,
        { device: 'recovery' },
        expect.any(Function),
      );
      expect(install.steps.map((s) => s.id)).toEqual(['detect', 'kernel6', 'verify']);
      backend.emit(uncutStep('kernel6'));
      expect(install.uncut).toBe(true);
      backend.emit({ kind: 'event', event: { type: 'result', status: 'ok' } });
      expect([install.screen, install.device]).toEqual(['done', 'recovery']);
    });

    it('needs no Python: the app repairs the Hub itself', async () => {
      const backend = fakeBackend({ ...READY, python: { status: 'missing' } });
      const install = new Install(backend);
      await install.load();
      expect(install.canStart).toBe(false);
      install.showRecovery();
      expect(install.canStart).toBe(true);
      install.showStart();
      expect(install.canStart).toBe(false);
    });

    it('retries the repair, and goes back to its screen when stopped', async () => {
      const backend = fakeBackend();
      const install = await recovery(backend);
      backend.emit({
        kind: 'event',
        event: {
          type: 'result',
          status: 'failed',
          error: { step: 'detect', code: 'recovery_not_found', message: 'No Hub' },
        },
      });
      expect(install.screen).toBe('failed');
      await install.retry();
      expect(backend.start).toHaveBeenLastCalledWith(
        READY.script,
        { device: 'recovery' },
        expect.any(Function),
      );
      backend.emit({ kind: 'stopped' });
      expect([install.screen, install.stopped]).toEqual(['recovery', true]);
    });
  });
});
