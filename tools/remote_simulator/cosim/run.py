"""Run only inside the network-disabled test container."""
import os
import socket
import subprocess
import sys
import time
from pathlib import Path

if not Path('/.dockerenv').exists() or set(os.listdir('/sys/class/net')) != {'lo'}:
    raise SystemExit('requires Docker --network=none')

sys.path.insert(0, '/tmp/lab/tests')
import hub_harness
from mock_hardware.mock_rf_router import CC2544VirtualRouter

# No fetch helper, TLS, external commands, accounts or saved configuration.
hub_harness.build_hub_fetch_test = lambda: '/nonexistent'
activity = {'id': '1', 'name': 'Apple TV', 'type': 'Custom',
            'startSequence': [{'type': 'Delay', 'delay': 40}], 'stopSequence': []}
with hub_harness.HubHarness(port=8089, config_dir='/nonexistent', dry_run=True,
        extra_config_files={'activities.json': {'activities': [activity]}, 'devices.json': {'devices': []}}) as hub:
    router = CC2544VirtualRouter(hub.mock_dir)
    router.start()
    children = []
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            sock.connect(router.hub_sock_path)
            env = dict(os.environ, LD_PRELOAD=hub_harness.MOCK_LIB,
                       HARMONY_MOCK_DIR=hub.mock_dir, HARMONY_MOCK_ROLE='hub', SIM_SOCKET=str(sock.fileno()))
            rf = subprocess.Popen(['/tmp/lab/hub-rf'], stdin=subprocess.PIPE, env=env, pass_fds=[sock.fileno()])
            children.append(rf)
            status, initial = hub.http_get('/api/activity')
            assert status == 200 and initial['activity'] != '1', initial
            print('Dry-run Hub before', initial, flush=True)
            remote = subprocess.Popen(['node', '/sim/cosim/remote.mjs', router.remote_sock_path])
            children.append(remote)
            for _ in range(600):
                status, state = hub.http_get('/api/activity')
                if status == 200 and state['activity'] == '1' and not state['busy']:
                    break
                if remote.poll() is not None:
                    raise RuntimeError('remote exited before Hub response')
                time.sleep(0.05)
            else:
                raise AssertionError((state, router.packet_log))
            print('Dry-run Hub after', state, flush=True)
            rf.communicate((state['activity']+'\n').encode(), timeout=3)
            assert rf.returncode == 0, rf.returncode
            assert remote.wait(timeout=4) == 0
            assert [e['msg_type'] for e in router.packet_log] == ['0x15', '0xa'], router.packet_log
            print('PASS slot 1, virtual RF both directions', router.packet_log)
    finally:
        for proc in children:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=2)
        # Let the router leave its select loop before stop() closes the listeners.
        router.running = False
        router.worker_thread.join(timeout=2)
        router.stop()
        if router.worker_thread.is_alive():
            raise RuntimeError('virtual RF router failed to stop')
