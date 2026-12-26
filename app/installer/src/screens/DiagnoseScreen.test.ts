import { render, screen, within } from '@testing-library/svelte';
import { setLocale } from '@ui/lib/i18n/index.svelte';
import userEvent from '@testing-library/user-event';
import type { CheckEvent, Output, StepEvent } from '../lib/backend';
import { Install } from '../lib/install.svelte';
import { fakeBackend, step } from '../test/fake-backend';
import DiagnoseScreen from './DiagnoseScreen.svelte';

const check = (event: Omit<CheckEvent, 'type'>): Output => ({
  kind: 'event',
  event: { type: 'check', ...event },
});
const SSH = check({
  group: 'hub',
  id: 'ssh',
  status: 'ok',
  message: 'root logs in over SSH at 192.0.2.10',
  key: 'check.ssh',
  params: { ip: '192.0.2.10' },
});
const SLOW = check({
  group: 'remote',
  id: 'speed',
  status: 'warn',
  message: 'Slow USB link: 24 KB/s up, 21 KB/s down.',
  key: 'check.speed_slow',
  params: { up: 24, down: 21 },
});
const DONE: Output = {
  kind: 'event',
  event: { type: 'result', status: 'ok', diagnosed: true },
};

async function diagnosing() {
  const backend = fakeBackend();
  const install = new Install(backend);
  await install.load();
  await install.showDiagnostics();
  render(DiagnoseScreen, { install });
  return { backend, install };
}

describe('DiagnoseScreen', () => {
  afterEach(async () => {
    await setLocale('en');
    localStorage.clear();
  });

  it('starts at once and shows each finding under what it is about', async () => {
    const { backend, install } = await diagnosing();
    expect(backend.start).toHaveBeenCalledWith(
      '/bundle/tools/install_hub.py',
      { device: 'diagnose', hubIp: null },
      expect.any(Function),
    );
    expect(screen.getByText(/^Checking…/)).toBeInTheDocument();
    backend.emit(SSH);
    backend.emit(SLOW);
    const hub = await screen.findByRole('list', { name: 'Hub' });
    expect(within(hub).getByRole('listitem')).toHaveTextContent(/192\.0\.2\.10.*OK/);
    const remote = screen.getByRole('list', { name: 'Remote' });
    expect(within(remote).getByRole('listitem')).toHaveTextContent(/not a hub.*Look at this/);
    expect(screen.queryByRole('list', { name: 'This computer' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Export report' })).not.toBeInTheDocument();
    backend.emit(DONE);
    expect(await screen.findByRole('button', { name: 'Export report' })).toBeEnabled();
    expect(install.screen).toBe('diagnose');
  });

  it('exports the findings in English, whatever the window’s language', async () => {
    const { backend } = await diagnosing();
    await setLocale('fr');
    backend.emit(SSH);
    backend.emit(DONE);
    await userEvent.click(await screen.findByRole('button', { name: 'Exporter le rapport' }));
    expect(backend.exportLog).toHaveBeenCalledWith('/home/user/harmony-ng-diagnostics.log', [
      'Harmony-NG installer diagnostics',
      '[ok] hub.ssh: root logs in over SSH at 192.0.2.10',
      '',
    ]);
    expect(await screen.findByText(/^Rapport enregistré dans/)).toBeInTheDocument();
  });

  it('stops on Cancel, stays on its screen, and checks again', async () => {
    const { backend, install } = await diagnosing();
    backend.emit(SSH);
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(backend.cancel).toHaveBeenCalledOnce();
    backend.emit({ kind: 'stopped' });
    expect(install.screen).toBe('diagnose');
    await userEvent.click(await screen.findByRole('button', { name: 'Check again' }));
    expect(install.checks).toEqual([]);
    expect(backend.start).toHaveBeenCalledTimes(2);
  });

  it.each(['start', 'remote', 'failed'] as const)('goes back to the %s screen', async (from) => {
    const backend = fakeBackend();
    const install = new Install(backend);
    await install.load();
    if (from !== 'start') await install.showRemote();
    if (from === 'failed') {
      await install.startRemote();
      backend.emit({ kind: 'failure', code: 'no_result', detail: 'exit 1' });
    }
    const { device, failure } = install;
    expect(install.screen).toBe(from);
    await install.showDiagnostics();
    render(DiagnoseScreen, { install });
    backend.emit(DONE);
    await userEvent.click(await screen.findByRole('button', { name: 'Back' }));
    expect([install.screen, install.device, install.failure]).toEqual([from, device, failure]);
    if (from !== 'failed') return;
    await install.retry();
    expect(backend.start).toHaveBeenLastCalledWith(
      '/bundle/tools/install_hub.py',
      { device: 'remote', skipBackup: false },
      expect.any(Function),
    );
  });

  it('says why it could not run, or stopped early', async () => {
    const { backend } = await diagnosing();
    backend.emit({ kind: 'failure', code: 'no_result', detail: 'exit 1' });
    expect(await screen.findByRole('alert')).toBeInTheDocument();
    backend.start.mockRejectedValueOnce({ code: 'script_missing', path: '/b/diagnose.py' });
    await userEvent.click(screen.getByRole('button', { name: 'Check again' }));
    expect(await screen.findByText('/b/diagnose.py could not be found.')).toBeInTheDocument();
  });

  it('leaves the steps of an install alone', async () => {
    const { backend, install } = await diagnosing();
    backend.emit(step('root' as StepEvent['id'], 'start'));
    expect(install.steps.every(({ state }) => state === 'waiting')).toBe(true);
  });
});
