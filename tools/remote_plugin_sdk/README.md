# Remote plugin SDK

Apps for the Harmony-NG screen remotes (Linux 6.18 system): see
[docs/REMOTE_PLUGINS.md](../../docs/REMOTE_PLUGINS.md), sections 5 to 11.

| File | |
|---|---|
| `hng_app.h` | The SDK: one header over `payload/source/remote/remote_app_proto.h` |
| `hng_emu.c` | Runs an app on a PC as `remote_ui` would |
| `examples/snake` | A canvas app: a game |
| `examples/bt-pair` | A view app: Bluetooth pairing over the gateway's `bt.pair.*` |

This folder seeds the SDK of the remote plugin repository (`Harmony-NG/harmony-ng-remote-plugins`,
`sdk/`), which is still to be created.
