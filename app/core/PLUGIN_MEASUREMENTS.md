# Plugin measurement review

The API 1 library requires a measurement review for **each exact package**.
An unmeasured plugin can remain visible as incompatible or unmeasured. It
cannot earn a tested resource claim. No automatic upload or install follows a
successful check. This proposal runs on the review computer.

## What clients can show

Use the shared Rust `plugin_measurements::Record` and the
[synthetic examples](tests/fixtures/plugin-measurements-v1.json). One record
covers one package, RAM class, firmware build and workload. Unknown counters
are null or omitted. Preserve absence in other languages. Use unsigned integer
bytes except where the field names a different unit.

| Field | Meaning |
| --- | --- |
| `key.plugin_id`, `key.version` | Exact manifest strings. Preserve case. |
| `key.package_sha256` | Lowercase SHA-256 of the actual download archive, including its ABI choice. |
| `key.ram_mb`, `mem_total_kb` | Nominal 32 or 64 MB and measured physical memory in KiB. Require an authenticated total in 24576–32768 or 57344–65536 respectively. |
| `key.firmware_build` | Lowercase SHA-256 of the exact reviewed firmware build inventory including kernel, runtime and daemon hashes. Keep the same inventory bytes with the test record. A display version alone is ambiguous. |
| `source` | `release_benchmark`, `device_reading` or `fixture`. The host supplies provenance separately. |
| `sample` | Versioned scenario ID, last sample time in Unix seconds UTC, seconds per phase, sample interval in milliseconds, count of complete paired runs. |
| `download_bytes`, `unpacked_bytes` | Actual archive length and sum of expanded regular file lengths including the manifest. |
| `installed_bytes` | Measured plugin directory size after install on a clean test Hub. Use the Hub inventory's byte count. Report mutable device data separately. |
| `peak_temp_install_bytes` | Highest additional temporary storage in use during download, unpacking and cleanup, relative to the clean starting point. Keep the maximum across trials. |
| `baseline`, `enabled` | Whole-Hub `idle_bytes` and `peak_active_bytes` for the matched control and plugin-enabled runs. |
| `process_rss` | Optional idle and peak active RSS for a separately running plugin. Omit for an in-process input. |
| `hub_used_bytes`, `process_rss_bytes` | Optional connected snapshot only. Use duration and interval zero and one sample. Never label a snapshot as a timed idle or peak measurement. |

Keep the regular discovery capacity hint unchanged. Never put per-plugin
metrics, memory availability, identities or telemetry in mDNS. A discovery hint
alone cannot select a benchmark. With a permitted connected response, bind the
sample in memory to the stable Hub, account and connection generation. Clear on
switch, disconnect or access change. Never persist those identifiers in the
benchmark. The UI makes no periodic requests and performs no writes. On older
Hubs without the counters, keep the missing details unknown.

`select` requires a single exact match within a separately supplied source.
Display **This Hub**, **Release benchmark**, or **Demo data**. Show the scenario,
sample age and number of runs in details. Unknown, invalid, stale, duplicated,
wrong-build and untrusted records cannot supply numbers. A current observation
can show partial fields. Do not fill the gaps with an unrelated source.
Re-evaluate on display, refresh and any explicit action. Proposed expiry is
60 seconds for a current snapshot and 90 days for a reviewed benchmark.
Reject future times and version or schema mismatches. Parse the raw record
directly with strict typed decoding before use. Review signatures and exact
archive identity outside the measurement parser.

## Repeatable hardware protocol

Run this protocol only on owner-approved test equipment, one 32 MB and one
64 MB Hub for each supported package ABI. Physical results are pending.
Keep an independent verified recovery copy and a tested way back before any
change. Do not run a deployment from the library or expose private samples.

1. Freeze the board class, build inventory, allocator, service set, network
   conditions and scenario. Verify the artifact digest and manifest against the
   trusted release selection. Record archive size before unpacking. Retain only
   sanitized, separately reviewed evidence outside the archive.
2. Perform at least three independent paired trials per class with equal
   warm-up and at least 60 seconds for **each** idle and active phase. Use a
   documented external or approved test-rig sampler on the same cadence in
   both arms, at least once per second. Record the actual interval. The app
   does not start a sampler or add a persistent service. If temporary allocation
   peaks cannot be captured reliably during install, leave that field unknown.
3. With the plugin absent, measure the baseline and run the same scheduled
   inputs against the fixture sink. Then install the pinned package through
   the approved test process, observing the temporary high-water mark, installed
   size and return to a stable idle state. Repeat the workload with the plugin
   enabled. For updates, repeat separately with the prior package present and a
   distinct documented scenario. Keep old and new install measurements separate.
4. For each sample, compute whole-Hub use as `MemTotal - MemAvailable` from the
   same observation, then convert KiB to bytes. Reject missing, impossible or
   substituted values. Record the median idle sample per trial and maximum
   sampled active use. Report the median of trial idle values and highest active
   peak separately for each arm. Keep the paired raw readings for review. State
   any run variability or missed transient peaks. The signed difference of
   the two reported levels includes noise and shared services. Never interpret
   it as guaranteed headroom.
5. Only attribute RSS to an identified, running, separate plugin process.
   Label it **Process RSS, includes shared pages**. Never sum process RSS,
   add it to a whole-Hub delta or charge the Hub daemon to an input profile.
   Never add temporary filesystem use to RAM already counted in whole-Hub use.
   Use the full unpacked size and existing flash reserve for storage planning.
   Keep temporary space separate. Neither active delta nor RSS predicts the
   additional memory required to install an update.
6. Stop the run on authorization loss, swapped hardware, mismatched builds,
   low-space errors, restart, lost commands, memory pressure or incomplete
   samples. Record failures. Verify prior settings, disable and restart behavior,
   responsiveness and cleanup before considering a platform supported.
7. Call `release_coverage` with the reviewed API 1 manifest, independently pinned
   keys in 32/64 order, measured download length, trusted benchmark records,
   scenario and review time. Run it separately for each archive and supported
   workload. The check enforces measurement coverage. Passing it still requires
   human review of headroom, failures and the original traces. Fixtures and
   connected readings cannot qualify. The proposed gate has no publishing hook.

## Two independent workload fixtures

* `lamp-local-v1` sends one Warm command per second to a local simulated lamp
  and verifies the response count. The control arm supplies equivalent traffic
  to a fixture sink with the plugin absent.
* `studio-keys-v1` alternates Cue and Hold button events once per second via
  a registered test source. Route to a counter with no equipment actions.
  Check each event once and no delivery after disable. Never initiate pairing.

The [example manifests](tests/fixtures/plugin-manifests-v1.json) and numeric
records are fictional. Use a new scenario ID for a real plugin and document
its exact workload before measurement. A 64 MB result cannot stand in for
a 32 MB run.

```sh
cargo test --manifest-path app/Cargo.toml -p hng-core --test plugin_measurements
```
