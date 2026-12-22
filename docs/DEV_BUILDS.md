# Development builds over OTA

Untested builds that a v4 Hub (the Linux 6.18 system) and its remotes can install over the air,
for testing: the nightly build of `main`, the build of one pull request at one commit, and the
build of one branch. A Hub installs one only when its owner put it on that build's channel, with
authentication on. Stable and beta Hubs never install a development build, whatever server they
are pointed at.

Roadmap task 6.14. The HTTP side is in [API.md, section 2.4](API.md#24-development-builds-nightly-pull-request-and-branch-builds).

## 1. For testers

1. Turn authentication on (web app: **Settings**, **Users and access**, **Require sign-in**). While it is
   off every device on the network is an admin on the Hub, so the Hub refuses development
   channels then. Turning authentication off later puts the Hub back on `stable`.
2. Back up the configuration (**Settings**, **Backup**). A newer build may write settings an older release
   reads differently.
3. Make sure SSH to the Hub works and keep the release bundle at hand: a build that breaks the
   updater itself can only be replaced with `build/deploy_hub.py`.
4. Web app: **Settings**, **Hub**, **Software update**, **Channel** (legacy web UI: **System**,
   **Software Update**, **Update channel**):
   - **Nightly**: the newest build of `main`;
   - **Development build**: a list of the published builds of pull requests and branches; pick one
     and **Follow this build**.
5. **Install**. A v4 install also writes the kernel partition (each install, never by
   itself).
6. Remotes: after the Hub, update each remote from the **Remotes** page (the remote's own update
   mark does not show development builds). The remote image must be the Hub's version: when the
   nightly moved on after the Hub update, update the Hub first. For a `v4-time64` build, see
   below for remotes (a transition Hub updates them before step 5).
7. Going back: **Channel** **Stable**, then **Install**. The Hub offers the
   release the build was based on, or a newer one, although its version is lower than the build's
   (`4.0.0` after `4.0.0.57`). Then update the remotes the same way. While that base is only a
   pre-release (`main` is ahead of the stable branch between a pre-release and its release, and
   after a version bump before its release), Stable has no such release: choose **Beta** instead, which has it once the pre-release is out; when neither channel has
   it, install a release with the release bundle (`build/deploy_hub.py`). The check says so
   instead of "up to date". This is for `v4` builds; a Hub that took a `v4-time64` build goes
   back as described below.

**`v4-time64` builds** (the pull request comment names the platform). From #367 on, builds are
for the platform `v4-time64` (uClibc-ng 1.0.59, 64-bit `time_t`), not `v4`. A plain v4 Hub
refuses such a build (the check may offer it, the install then ends with "Update refused") and
its build list does not show it.

- A Hub already on `v4-time64` (it installed an earlier `v4-time64` build) takes the next one
  with steps 4 and 5.
- A v4 Hub that runs the transition release (#416: its development build, or a release that has
  it) first updates each remote (see Remotes below: before the crossing, not after it), then sets
  the channel through the API instead of step 4: `POST /api/update-channel` with
  `{"channel": "pr:367"}`, then step 5. That install is the crossing: it replaces the system.
  (Over MQTT the `update_channel` action refuses a development channel unless the Hub logs in to
  the broker.)
- Remotes (on a transition Hub before step 5, otherwise step 6): a `v4-time64` Hub sends its remote image only to a remote whose `remote_ui`
  reports the Linux 6.18 system (`RF_CAP_TIME64_KERNEL`). The transition release's `remote_ui`
  reports it, from the running kernel. So, while the Hub still runs the transition release,
  update each remote from the **Remotes** page; a remote on the stock kernel (2.6.37) also gets
  Linux 6.18 over USB with `tools/install_remote_kernel6.py` (it keeps `/data/remote_ui`). After
  the crossing the **Remotes** page updates them. Only a remote the Hub could not update before
  the crossing (it still runs an older `remote_ui`) needs USB: build the pull request's
  `remote_ui`, at the build's commit (`bash build/compile_all.sh remote`, with the ARM 2026.08-1 toolchain in `build/toolchains`),
  then install it with `python remote/deploy_remote.py`.
- Going back (instead of step 7): no update channel leads back to `v4`, a `v4-time64` Hub follows
  the `v4-time64` builds and releases only. Install a `v4` release with its release bundle
  (`build/deploy_hub.py`; the transition release's, 4.0.0 beta3, the last `v4` release; an older 4.0.0 beta's works too) and
  answer yes when it offers to write the bundle's kernel and root file system. Never use
  `--skip-kernel-check` there: it would put `v4` programs on the `v4-time64` C library. The bundle
  of beta-2 or older leaves the Hub's platform mark (`/data/harmony/platform`) at `v4-time64`, which
  that beta ignores; the transition release's package carries the `v4` mark, so its update replaces it
  (#416).
  Then update the remotes from the **Remotes** page (a `v4` Hub sends its image to any remote).

What to expect:

- Versions are `x.y.z.N`: `x.y.z` is the release `main` was at when the build was made, `N` the
  workflow's run number. A newer build of your channel is offered as an update.
- An older build is installed only right after you choose the channel (to pick a pull request
  that was built before your current nightly, for example). Later, only newer builds.
- When a release comes out after a pull request was built, a Hub that installed the release
  cannot install that build: ask for a new build of the pull request.
- Builds of closed pull requests and of deleted branches are removed; a Hub on such a channel
  then reports "No build published for the pr:317 channel".

## 2. For maintainers

### 2.1 Making a build

- **Nightly**: runs every night at 02:30 UTC when `main` changed since the published nightly
  (**Actions**, **Development OTA builds**, **Run workflow** with kind `nightly` and `force` builds
  it again). The nightly is always `main`'s head: leave the commit empty (any other commit is
  refused; build it as kind `pr` or `branch`). The workflow runs from `main` only ("Use workflow
  from" another branch is refused by the plan job).
- **Pull request**: read its diff first: the build runs as root on every Hub that selects it.
  **Run workflow**, kind `pr`, the number, and the full 40-character head commit you read. The
  workflow refuses a closed pull request, one that does not target `main`, and one whose head is
  no longer that commit (a new push needs a new run). It comments on the pull request when the
  build is published.
- **Branch**: kind `branch`, the branch name and its 40-character head commit. The folder name is
  the branch name with `/` as `-` (1 to 64 of `A-Z a-z 0-9 . _ -`).

Anyone with write access to the repository can start a build (the dispatch is the approval).

A tree is refused when it predates development builds (no `payload/source/ota_channel.h` or
`build/ci_build_all.sh`: such a build could never leave the development channel), has no Linux 6.18
system, or has another `payload/source/ota_keys.h` than `main`: merge or rebase it on `main`.
Nothing is built while `VERSION` on `main` is 3.x or `main` has no development key; the nightly
then ends with a notice.

Do not rename `.github/workflows/dev-ota.yml`: its run number is the fourth version field, and a
renamed workflow counts from 1 again (the publisher then refuses every build of a channel that has
one as not newer).

### 2.2 How it is built and published

| Job | Runs | Can |
|---|---|---|
| plan | `main`'s `scripts/dev_ota_plan.py` | read the repository; decides the commit, the version (base from `main` and the newest release tag, never the build's own `VERSION`), the channel (the platform is the build's, see below) |
| build | the commit's `build/ci_build_all.sh` (untrusted code) | read the repository; restore the toolchain caches (`cache-mode: read`: it cannot save one), download (SHA-256 checked) the toolchains no cache holds and the commit's tree uses: Bootlin 2017.05 for MIPS and ARM when its `compile_all.sh` does not name 2026.08-1; when it does, 2026.08-1 for MIPS and ARM plus MIPS 2017.05 (the rescue `hub_util`), no ARM 2017.05 (a failed 2026.08-1 download is a warning: that build then stops in `compile_all.sh`); upload an artifact |
| publish | `main`'s `scripts/publish_dev_ota.py`, Environment `ota-dev` | sign with the development key and push the branch `ota-dev` |
| comment | shell | comment on the pull request (version, commit and the published platform, with the steps for that platform) |
| sweep | `main`'s `scripts/publish_dev_ota.py --sweep-only`, Environment `ota-dev` | only when the nightly is skipped because `main` did not move: remove the builds of closed pull requests and deleted branches (no signing key; pushes only when a folder goes) |

The publish job reads the artifact as data, outside the checkout: it takes only
`hub_ota.tar.gz`, `bin/arm/remote_ui.ota.gz` (and `bin/arm/remote_ui-shared.ota.gz` when the build has one), the two `kernel6/` images and `platform` (regular
files, 32 MB per build), checks that `hub_daemon` and `remote_ui` carry the version, and writes a new
`manifest.json` (`version`, `ota_installable`, `platform`, `dev: {channel, kind, pr, branch,
sha, run, built_at}`, `files`) signed with `OTA_DEV_SIGNING_KEY`. It refuses a key that is not in
`OTA_DEV_PUBKEYS` or that is a release key, and a version that is not newer than the build its
folder holds (a re-run of the same commit is allowed). Other folders do not count: two runs started
together may publish in either order. Before it signs anything it checks that the build
job could not save a cache (a canary entry the build job tries to save before it runs any build
code): if the entry exists, `cache-mode` was not enforced and nothing is signed (then build pull
requests in a container that cannot reach the runner, and delete the entry). `platform` is what the
build's binaries are for (`build/output/platform`, written by `build/compile_all.sh` from #367
on): exactly `v4` (uClibc-ng 1.0.24) or `v4-time64` (uClibc-ng 1.0.59, 64-bit `time_t`) after
leading and trailing white space, anything else (empty included) is refused; a build without the
file (a tree before #367) is `v4`. The manifest, `build.json` and the build's entry in
`index.json` name it, and the publish job hands it to the comment job.

Branch `ota-dev` holds one squashed commit, replaced at every publish: `index.json` (the build
list the Hub's `GET /api/update-dev-builds` reads and checks: `{"builds": [...]}`, each entry
with its own `platform`; a Hub lists only the builds of its platform), `nightly/`, `pr/<N>/`,
`branch/<folder>/`, each with `VERSION`, `release.json`, `build.json`, `manifest.json`,
`manifest.json.sig` and the files. Retention: the nightly and the 10 newest pull request and
branch builds; closed pull requests and deleted branches go; 250 MB in all. Retention runs at
every publish and, when the nightly is skipped because `main` did not move, in the sweep job;
not when the nightly is skipped for another reason (no development key yet, `VERSION` 3.x). To keep a clone small:
`git clone --single-branch --branch main https://github.com/Harmony-NG/harmony-ng.git`.

### 2.3 One-time setup (repository admin)

1. The development key pair:
   ```
   cc -O2 -Ipayload/source -o /tmp/ota_sign tools/ota_sign.c payload/source/tweetnacl.c
   /tmp/ota_sign keygen
   ```
   Put the printed public key line into `OTA_DEV_PUBKEYS` in `payload/source/ota_keys.h` (a pull
   request: only firmware built after it can follow development builds) and keep the secret.
   Never use the release key, and never put the development key in `OTA_RELEASE_PUBKEYS`.
2. Environment **ota-dev** (Settings, Environments): deployment branches and tags: `main` only;
   no required reviewers (they would stop the nightly). Secrets:
   - `OTA_DEV_SIGNING_KEY`: the secret of step 1;
   - `OTA_DEV_DEPLOY_KEY`: the private half of a deploy key (step 3).
3. A deploy key with write access (Settings, Deploy keys): `ssh-keygen -t ed25519 -f ota_dev_deploy -N ''`,
   public half as the deploy key, private half as `OTA_DEV_DEPLOY_KEY`. **Only after steps 4 and
   6**: a push made with a deploy key starts workflows, and a workflow on any branch it can write
   reads the repository's secrets. Without step 4 the key could push a branch other than
   `ota-dev`; without step 6 such a branch could carry a workflow that reads the release key.
4. Rulesets so that this key can push only `ota-dev` (Settings, Rules, Rulesets):
   - a branch ruleset, target **All branches**, excluding `ota-dev`; rules "Restrict creations",
     "Restrict updates", "Restrict deletions", "Block force pushes";
   - a tag ruleset, target **All tags**, the same rules;
   - bypass list of both: the roles that push branches and tags today (Repository admin, and the
     Maintain and Write roles) and the GitHub Actions app (the release workflow pushes `main`,
     `ota`, `ota4`, `ota-beta` and the tags with its own token), never "Deploy keys".

   The workflow's own token is read-only in every job that runs build code. Check after setting
   it up, with the deploy key: a push to `ota4` and a push of a new branch name (for example
   `deploy-key-check`) are both refused, a push to `ota-dev` works (open question: confirm the
   bypass list behaves this way for deploy keys).
5. The branch `ota-dev` needs no setup: the first publish creates it.
6. Required before step 3: `OTA_SIGNING_KEY` (the release key) moves from the repository secrets
   to an Environment `release` with deployment branches and tags "main and tags v*" only, and the
   job that signs (`publish-release` in `release.yml`) declares `environment: release` (a pull
   request of its own, outside this feature). Recommended as well: `cache-mode: none` in
   `release.yml` and `release-promote.yml` (a release should not restore caches at all).

### 2.4 Security model in short

- Two keys, decided in C in one place (`payload/source/ota_verify.c`, `ota_manifest_accept`, used
  by `update.sh` through `hub_util ota-verify` and by `hub_rf` for the remote image): a release key
  on every channel; the development key only on the development channel the signed manifest names
  (byte for byte) and only for the Hub's own platform (`platform: "v4"` on a v4 Hub). A manifest
  naming another platform is refused on every channel; with #416, the transition release also
  takes the crossing to `v4-time64` with its Linux 6.18 system images. Firmware without a development key, and every release before this feature,
  refuses all development builds.
- The channel is read by C from `/data/harmony/update_channel` (`hub_util ota-channel` for
  `update.sh`): never passed in by a script.
- While authentication is off the Hub refuses development channels, the build list, and check
  and apply on a development channel (REST, WebSocket and MQTT). A development channel found at
  daemon start with authentication off, or set when authentication is turned off (or the last
  account removed, or a restore without accounts), goes back to `stable`: the channel file, the
  one-shot marker and the last check are removed, so `update.sh` stops using it too.
- MQTT commands run as admin whatever the Hub's accounts say (the broker is trusted). A broker
  without accounts is a network without accounts, so the `update_channel` action over MQTT
  refuses a development channel unless the Hub logs in to the broker with a user name and a
  password (MQTT settings). Going back to stable or beta over MQTT always works; `update_apply`
  installs only what the channel already chosen offers. Whoever holds the broker login can still
  move the Hub to a development channel: treat it like an admin account.
- A remote image that `hub_rf` keeps in `/tmp` after a transfer that can be resumed (a sleeping
  remote, a lost acknowledgement) is sent again without a new manifest check. So a channel change
  and the reset to stable remove it, and `hub_rf` records next to it the channel it was checked
  for (`/tmp/remote_ui.ota.channel`, and `/tmp/remote_ui-shared.ota.channel` for the
  shared-library image; tied to the image by its SHA-256): an image checked for
  another channel, or one without a record while the Hub is on a development channel, is fetched
  and checked again. An image staged by hand (`deploy_hub.py --stage-remote-ota`) is still sent
  on stable and beta.
- On a development channel the source is always the official `ota-dev` folder: a custom source
  or token is never used with the development key.
- The build job never has a secret or a write token; the signing job never runs the build's code;
  no `pull_request_target`.

## 3. Hub side files

| File | Written by | Meaning |
|---|---|---|
| `/data/harmony/update_channel` | `POST /api/update-channel`, `update_channel` action | `beta`, `nightly`, `pr:<N>`, `branch:<folder>`; absent = stable |
| `/data/harmony/update_channel_switch` | a channel change to a development channel | the one-shot marker: an older build of that channel may be installed once; removed by the next good update, or by a check that finds the channel's published build not older than the installed one |
| `/data/harmony/installed_build` | `update.sh` after a good install of a development build | its version, channel and commit, from its signed manifest (the page of a branch channel links to that commit); removed by a release install |
| `/tmp/update_dev_index.json` | `update.sh dev-list` | the fetched build list (checked by `hub_daemon`) |
| `/tmp/remote_ui.ota.channel`, `/tmp/remote_ui-shared.ota.channel` | `hub_rf`, after a remote image (static, shared-library) was checked | the channel a retained remote image was checked for, and its SHA-256 |
| `remote_slot<N>_version.json` `ota_sent` | `hub_rf` after a good RF update | the full version the remote got (it reports three fields) |
