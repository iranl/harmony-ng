# Contributing to Harmony-NG

Thank you for helping. These rules keep reviews quick and Hubs working. For questions, ask on
[Discord](https://discord.gg/jRBYkZa4sG) or open an issue.

## Before you start

- For a large feature or a change of design, open an issue first and agree on the approach.
  [`docs/ROADMAP.md`](docs/ROADMAP.md) shows what is planned and what is taken.
- Report security problems privately through GitHub's security advisories, not in a public issue.

## Core, plugins and device templates

This repository is the core. It generally takes code that many kinds of devices can use. What one
brand or model needs goes in [harmony-ng-plugins](https://github.com/Harmony-NG/harmony-ng-plugins):

- **Values** for one model (ports, payloads, IR codes, the Bluetooth identity a host expects) go in
  a device template.
- **Code** for one kind of device (a network protocol, pairing, state reports) goes in a plugin.

When a template or plugin cannot do what a device needs, core gets the smallest generic hook that
lets it, and Hubs that do not use it work as before. Open an issue first that says what the device
needs and proposes the hook. The Hub's radios and standard inputs (IR, RF, the Bluetooth stack, HID
keyboards and remotes) are core. The web app and the legacy web UI have no screen for one brand or
model either. The rules and an example are in
[`docs/PLUGINS.md`](docs/PLUGINS.md#where-a-change-belongs-core-template-or-plugin).

## Pull requests

- **One topic per pull request.** Put unrelated changes in separate pull requests. Small ones are
  reviewed sooner.
- **Draft pull requests are usually not reviewed.** Maintainers can make an exception when they find
  it warranted. Mark the pull request as ready when you want a review.
- **CI is green and there are no conflicts with `main`.** Merge `main` into your branch when it
  conflicts. A pull request that fails either is not up for review. If a failure is not caused by
  your change, say so in a comment. On your first pull requests from a fork, CI starts once a
  maintainer approves the run; until then, nothing is missing on your side.
- **Keep "Allow edits by maintainers" enabled** so maintainers can merge `main` or fix a small
  typo without another review round.
- **Commit messages.** `main` uses [Conventional Commits](https://www.conventionalcommits.org/)
  (`fix(webui): ...`, `feat(bluetooth): ...`, `docs: ...`). Since pull requests are merged with
  their commits, use that format.
- **Say what you tested.** Name the Hub or remote model, the kernel and what you tried. If you did not
  test on hardware, write that plainly; it is no reason to refuse a pull request.
- **Link the issue.** Write `Closes #123` when you checked that the change fixes what the issue
  reports, on a device or with a test that reproduces it. When the cause is a guess, or the
  reporter still has to confirm it, write `Refs #123`.
- **Say what people must do or know when they update.** When your change needs it, put one or more of
  these lines in the description, each on one line and in words a user understands. For example:

  ```text
  Before the update: save your button map, the new format does not read the old one.
  After the update: open Settings, Remotes and update each remote.
  Known problem: the first start after the update takes a few minutes.
  ```

  The draft of the release notes (`scripts/draft_release_notes.py`) collects them. A line can also be
  added after the merge, until the release.

### After a review

1. Push your changes to the same branch.
2. **Post a comment that says what you did** for each review point. If you did not follow a point, say
   why.
3. **Do not make major changes to the pull request description.** Reviewers have read it already and
   do not see what changed in it. Small corrections are fine; everything else goes in the comment.

Your pull request is up for review again **only after that comment**. Pushing commits alone does not
put it back in the queue.

### Labels

Maintainers set these to show who acts next:

| Label | Meaning |
|---|---|
| `waiting on review` | The author is done; a maintainer reviews next |
| `review in progress` | A review is running: wait for its comment before you push more |
| `waiting on PR author` | There are review points or a conflict to answer |
| `needs main merge` | Conflicts with `main`: merge it into your branch |
| `needs Hub test` | Waits for a test on a Hub or remote |
| `blocked` | Waits for another pull request or issue |
| `ready to merge` | Reviewed, nothing left to fix |
| `api change` | Changes the API: `docs/API.md` and clients may need an update |

## Code and documentation

- **Documentation goes with the code**, in the same pull request:
  - a change to the HTTP, WebSocket or MQTT API updates [`docs/API.md`](docs/API.md), and the HTTP part
    also [`docs/openapi.yaml`](docs/openapi.yaml). A new numbered section of `API.md` needs a row in
    [`docs/TEST_COVERAGE.md`](docs/TEST_COVERAGE.md), which CI checks (`none` is a valid proof);
  - a change to a function of the legacy web UI (`android-app/`) updates its row in
    [`docs/UI_INVENTORY.md`](docs/UI_INVENTORY.md), which CI checks. If no function changed, say so and
    a maintainer sets the label `no-inventory-change`.
- **Translations:** a new or changed text goes into every language of that UI. Machine translations are
  fine when they are listed as such. [`docs/TRANSLATIONS.md`](docs/TRANSLATIONS.md) explains how.
- **Tests:** add a test that fails without your change, where that is practical. The firmware tests are
  in `tests/`, and CI runs them on every pull request that needs them. When a test closes a gap, or
  is renamed or removed, change its row in [`docs/TEST_COVERAGE.md`](docs/TEST_COVERAGE.md).

Building and running the tests is described in the [README](README.md#building-from-source). For touchscreen remote UI changes, use the offline [firmware UI iteration loop](docs/FIRMWARE_UI_ITERATION_LOOP.md) (`tools/remote_simulator/iterate.mjs`).

## AI-assisted contributions

You may use AI tools. You are the author all the same: understand the change, check it yourself before
you open the pull request, and be able to answer the review. Do not let a tool reply to reviewers
in your place without reading what it says.

## Privacy

Never put these in code, documentation, pull requests, comments, logs or screenshots:

- private IP addresses, MAC addresses, serial numbers and RF addresses of your devices;
- passwords, tokens, account e-mail addresses, Wi-Fi names and SSH private keys;
- backups of a Hub or remote, which contain all of these.

Use placeholders such as `<HUB_IP>`, and read a log or a screenshot before you post it.

## Device safety

A mistake here can leave someone with a Hub that only a soldering iron brings back.

- Code that writes the kernel or root partition checks the image first, reads it back, and says what
  to do when the write fails.
- Flush writes and remount the flash file systems read-only before a restart. Use the existing
  paths (`payload/scripts/safe_reboot.sh`, `hub_util flash-image`) instead of new ones.
- On the Hub, the RF chip and the flash share one SPI bus. Only one process may open `/dev/rfspi`, and it
  must be stopped before a flash write or restart.
- Avoid repeated writes to flash. Temporary files go in `/tmp`.
- Test on a device you can recover. Keep its backup and the
  [recovery guide](docs/OFFLINE_UNBRICK_AND_ROOT_GUIDE.md) at hand.

## License

The project is under the [MIT License](LICENSE). By contributing you agree that your contribution is
published under it. Name the source and license of any code, icon or data you bring in. Files from
Logitech's firmware (images, icons, Bluetooth key files, binaries) do not go into the repository; the
tools copy them from the user's own Hub instead.
