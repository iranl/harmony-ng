# Plugin API 1 preflight

This is a client and package-review contract. The existing Hub still decides
what can be installed, run and changed. The reader makes no network requests.
Run `cargo test --manifest-path app/Cargo.toml -p hng-core --test plugin_contract`.

## How to migrate a package

Keep the ID and the device's command strings, configuration keys and saved
mappings stable. Build a new version with these four explicit fields.

| Direction | plugin_api | kind | capabilities | permissions |
| --- | --- | --- | --- | --- |
| Control equipment | 1 | `"device"` | `["device.commands"]` | `[]` |
| Receive buttons | 1 | `"remote"` | `["input.buttons"]` | `[]` |

See [two fictional manifests](tests/fixtures/plugin-manifests-v1.json).
The numeric API version is independent of the package version and Hub build.
A role describes direction. A capability applies only to that role. API 1
grants no additional permissions. Unrecognized capabilities, missing fields,
and extra permissions fail review. No name, ID or fallback role implies a grant.
An executable device plugin still needs a trusted publisher and host review.

* Devices retain a relative entrypoint, a device type and at least one default
  command in their own `PLUGIN:<id>:` namespace. They cannot define a remote.
* Inputs are declarative. They carry no executable, file list or device
  definition. The definition needs a registered transport, 1–64 distinct
  lowercase two-digit hex events, unique button names of up to 23 ASCII bytes
  and a version 1 mapper with a lowercase SHA-256 image reference. Optional
  plain-text labels must name real buttons and fit in 64 UTF-8 bytes.
  The host must independently check the **entire** supported profile including
  report shape, event set, approved image bytes and one hotspot per button.
  An image digest alone says nothing about available transport or image rights.
  With no matching registration, return false. No pairing rules or action URLs
  come from the manifest.

## Which data to use

Run `plugin_contract::inspect` on a parsed manifest for structural review.
Validate the original JSON for duplicate keys before decoding in the package
pipeline. A parsed value cannot detect keys discarded by a decoder. Keep
signature, digest, platform, minimum firmware, archive and runtime checks.
Inspect each exact release, including platform-specific candidates. Never
copy metadata from an older catalog entry onto a promoted version. An old
archive must retain its original identity. Publish a fresh digest for a new
version only after its [measured resource evidence](PLUGIN_MEASUREMENTS.md) passes review.

Run `plugin_contract::review` only on a fresh administrator-authorized
`GET /api/plugins` response. Determine access from the current connection.
Discard the snapshot on identity, account, permission or connection change.
A restricted or uncertain session gets an error. Never present that as an
empty inventory. The per-row lifecycle state is observed independently of
support. A running, incompatible installation stays visible. A missing API
requires an updated package from the publisher. For a newer unsupported API,
update the client or choose an API 1 package. Keep existing data in place.
Never uninstall, downgrade or retry an action as a side effect of review.

This reader issues no commands and enables no permissions. Hub support for
registered, profile-only inputs and per-release catalog metadata is a separate
prerequisite. Clients must not offer input installation on a Hub that only
accepts executable plugins.
