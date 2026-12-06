"""Slot-bound handset IR survives saves/reload; malformed targets never alter a device."""
import json
from pathlib import Path
from hub_harness import HubHarness


def read_device(hub):
    data = json.loads((Path(hub.data_dir) / 'config/devices.json').read_text())
    return next(d for d in data['devices'] if str(d['id']) == '1')


with HubHarness(port=9647) as hub:
    for slot in (1, 6):
        target = {'irRemoteSlot': slot, 'irRemoteId': f'HANDSET-{slot}'}
        status, response = hub.http_post('/api/device-save', {'deviceId': '1', **target})
        assert status == 200, (status, response)
        assert all(read_device(hub)[k] == v for k, v in target.items())
        assert read_device(hub)['touchLocalIr'] is True
    before = read_device(hub)
    for target in (
        {'irRemoteSlot': 7, 'irRemoteId': 'A'},
        {'irRemoteSlot': 1.5, 'irRemoteId': 'A'},
        {'irRemoteSlot': 0, 'irRemoteId': 'A'},
        {'irRemoteSlot': 1},
        {'irRemoteSlot': 1, 'irRemoteId': '../A'},
    ):
        status, response = hub.http_post('/api/device-save', {'deviceId': '1', 'name': 'Must not change', **target})
        assert status == 400, (status, response)
        assert read_device(hub) == before
    status, response = hub.http_post('/ir/device', {'deviceId': '1', 'irRemoteSlot': '3', 'irRemoteId': 'FORM-3'})
    assert status == 200, (status, response)
    assert read_device(hub)['irRemoteSlot'] == 3
    status, response = hub.http_post('/api/device-save', {'deviceId': '1', 'name': before['name']})
    assert status == 200
    assert read_device(hub)['irRemoteId'] == 'FORM-3'
    saved = json.loads((Path(hub.data_dir) / 'config/devices.json').read_text())

with HubHarness(port=9647, extra_config_files={'devices.json': saved}) as hub:
    assert read_device(hub)['irRemoteSlot'] == 3
    assert read_device(hub)['irRemoteId'] == 'FORM-3'
    status, response = hub.http_post('/api/device-save', {'deviceId': '1', 'irRemoteSlot': 0, 'irRemoteId': ''})
    assert status == 200, (status, response)
    assert read_device(hub)['touchLocalIr'] is False
    assert read_device(hub)['irRemoteSlot'] == 0
print('PASS: slot targets persist, reload, reject invalid requests and return to Hub IR')
