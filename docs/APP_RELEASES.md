# Releases of the web app and of `hng-core`

The web app (`app/ui`) and the Rust library of the device tools (`hng-core`, in `app/core`) have
releases of their own, so that an app in another repository, such as
[`harmony-ng-tauri`](https://github.com/Harmony-NG/harmony-ng-tauri), builds on a fixed version of
them (roadmap task 5.20). They are apart from the firmware's releases: other tags, other versions,
another workflow (`.github/workflows/app-release.yml`).

| | Web app | `hng-core` |
|---|---|---|
| Tag | `ui-v<x.y.z>` | `hng-core-v<x.y.z>` |
| Version in | `app/ui/package.json` and `package-lock.json` | `app/Cargo.toml` (`workspace.package`) and `Cargo.lock`; `hng` and the installer app share it |
| Checks before it is published | `app-ui.yml` | `app-rust.yml` |
| Files | `harmony-ng-ui-v<x.y.z>.tar.gz` (the built app, `index.html` at its root) and `SHA256SUMS` | none: Cargo takes the tag |

Versions follow [Semantic Versioning](https://semver.org): before 1.0.0, a change that breaks an app
built on it raises the middle number, anything else the last one. The notes of a release name the
firmware version of its commit (`VERSION`), which the web app also shows as its own under
Settings > App > About.

## Cut a release

1. In a pull request, raise the version:
   - web app: `npm version <x.y.z> --no-git-tag-version` in `app/ui`;
   - `hng-core`: `version` under `[workspace.package]` in `app/Cargo.toml`, then `cargo check` in
     `app/`, which updates `Cargo.lock`.
2. Once it is merged, tag its commit on `main` and push that tag alone:

   ```sh
   git fetch origin main
   git tag ui-v0.1.0 origin/main
   git push origin refs/tags/ui-v0.1.0
   ```

3. The workflow **App Release** checks the tag, runs the checks of the table, then publishes the
   release. It stops before anything is published when the tag does not fit the version in the
   tree, when its commit is not on `main`, or when a check fails.

When a check failed for a reason outside the code (a download, a runner), run the failed jobs
again. When the code is at fault, fix it and release the next version: do not move a tag that was
pushed, an app may have pinned it already. A published release is not replaced either; a second
run on its tag fails.

## Always a pre-release

These releases are marked as pre-releases, also after 1.0.0. **Do not clear that mark.** A Hub that
cannot read the `VERSION` file of its update channel asks GitHub for the repository's latest
release (`payload/scripts/update.sh`), and so does the legacy web UI. GitHub never returns a
pre-release there, so the answer stays a firmware release. `tests/test_app_release.py` checks this,
and that the tags start no firmware release.

## Use a release

### `hng-core`

```toml
[dependencies]
hng-core = { git = "https://github.com/Harmony-NG/harmony-ng", tag = "hng-core-v0.1.0" }
```

`Cargo.lock` records the commit of the tag; commit it, and build with `--locked`.

### Web app

Keep the version and the archive's SHA-256 (from `SHA256SUMS`) in the app's repository, and check
the download against it:

```sh
version=0.1.0
sha256=<from SHA256SUMS>
archive=harmony-ng-ui-v$version.tar.gz
curl -fsSLO "https://github.com/Harmony-NG/harmony-ng/releases/download/ui-v$version/$archive"
echo "$sha256  $archive" | sha256sum -c -
mkdir -p ui && tar -xzf "$archive" -C ui
```

In Tauri, `build.frontendDist` of `tauri.conf.json` then names that folder. Its addresses are all
relative, so it opens from any path.

## Not covered

The `hng` binaries are not part of these releases, and they are not signed: signing for Windows and
macOS needs certificates and secrets that only the maintainers can add to the repository.
