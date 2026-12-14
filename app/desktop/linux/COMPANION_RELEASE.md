# Releasing Linux Companion

The [Linux Companion workflow](../../../.github/workflows/linux-companion.yml) publishes
the standalone controller for Intel/AMD and ARM64. The combined Linux Setup download,
Hub firmware, device updates and store accounts have separate release processes.

| Event in `avias8/harmony-ng` | Result |
| --- | --- |
| Relevant pull request to `main` | Read-only builds and package tests on both native runners |
| Relevant push to `main` | Tested builds plus `linux-companion-downloads` in Actions, with checksums and GitHub attestations |
| New `linux-companion-preview-N` tag on that branch's history | Rebuild, run the same tests, attest, publish a GitHub prerelease and refresh the download page |
| A manual build, a tag move or deletion, an unrelated tag or a failing check | No publication |

## Publish the next preview

1. Push the reviewed changes to `main`. Check [the branch build](https://github.com/avias8/harmony-ng/actions/workflows/linux-companion.yml) and the Companion version in [companion-version.txt](../assets/companion-version.txt). When changing that version, also update the version in the [AppStream source](companion/io.github.avias8.harmonyng.companion.metainfo.xml).
2. Fetch the branch and tags, and review the commit and existing preview numbers.

   ```sh
   git fetch origin main --tags
   git log -1 --oneline origin/main
   git tag --list 'linux-companion-preview-*' --sort=-v:refname | head
   ```

3. Pick the next unused positive integer. Keep counting across desktop versions. Set `N` to that number in your shell. **Pushing this tag publishes the preview** once checks pass. Push only this tag. Leave existing tags in place.

   ```sh
   tag="linux-companion-preview-${N:?Set N to the next preview number}"
   git tag "$tag" origin/main
   git push origin "refs/tags/$tag"
   ```

4. Follow the [Linux Companion run](https://github.com/avias8/harmony-ng/actions/workflows/linux-companion.yml) and the subsequent [Pages deployment](https://github.com/avias8/harmony-ng/actions/workflows/pages.yml). Confirm the visible preview number and both CPU choices on the [download page](https://www.avivarma.ca/harmony-ng/companion/).

Reserve the tag prefix for release maintainers. The release workflow uses the repository's
built-in token. The build jobs have read access. The attestation job runs without a source
checkout. Only the tag publication job can write repository contents. It uses a sparse
checkout of the publisher, version and release notes and never starts downloaded executables.

## What gets published

The release contains two Debian packages, two Flatpak bundles and `SHA256SUMS.txt`.
Screenshots stay in Actions. The Debian version uses `X.Y.Z~previewN`. Development builds
use `X.Y.Z~dev` so a candidate sorts below a numbered preview of the same version.
The app's `--version` output and software-center metadata identify tagged builds as
`X.Y.Z-preview.N`. Flatpak stays on the beta branch. The files are unsigned, update
manually and carry verifiable GitHub build provenance. The release notes include exact
download and verification commands for the tag.

Both architectures must pass Rust tests, Clippy, package inspection, X11 and Wayland
launches and control of a simulated Hub. The publisher checks the tag and commit, verifies
the five attested files and confirms the GitHub asset digests while the release is still a
draft. It leaves the repository's latest stable release unchanged.

## Recovering a failed run

- **Test or build failure.** Inspect the failing job. Retry a transient failure. If the source needs a fix, push it and use a fresh tag.
- **Interrupted upload.** Re-run the failed job in the same workflow run. It can add missing files to its own draft when the existing bytes match. A conflicting draft or asset stops the job for review. Never move a published tag or overwrite a public download.
- **Site refresh failure.** A published release remains available. Rerun the failed job, or run Deploy GitHub Pages on `main`. The site selects the highest complete numbered Companion preview. It does not use GitHub's repository-wide latest release.

Run `python3 -B app/desktop/linux/test_companion_release.py` from the repository root with
Python 3.11 or newer for offline publication tests. The Debian ordering test needs `dpkg`.
The native jobs use Ubuntu 24.04. For local packaging, see the [desktop guide](../README.md#linux).
