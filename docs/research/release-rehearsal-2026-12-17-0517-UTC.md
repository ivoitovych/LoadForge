# Rehearsing the release path that has never run

Written 2026-12-17 05:17 UTC. Research only: no code changed, no tag pushed, nothing published. ROADMAP item 45.

## The question

`.github/workflows/release.yml` has a `build` job that has run on pull requests many times. Its tag check and its `publish` job have never run, because both are guarded by `startsWith(github.ref, 'refs/tags/v')` (`release.yml`, the step "The tag is the version the binary reports" and the job `publish`). How can every step except "make it public" run before 1.0, and leave nothing public behind?

## What is true now

| Fact | Pointer |
|---|---|
| Triggers: tag push `v[0-9]+.[0-9]+.[0-9]+*`, `workflow_dispatch` (no inputs), pull requests touching `packaging/**`, the workflow, two check scripts | `release.yml` `on:` |
| Default token is `contents: read`; only `publish` has `contents: write` | `release.yml` `permissions`; journal 34 D4 |
| `build` (x86-64 and ARM64): build, tag-equals-version check (tag runs only), `sudo packaging/test-deb.sh`, `sha256sum -c`, upload artifact | `release.yml` job `build` |
| `publish` merges the per-architecture checksum files into one `SHA256SUMS`, writes notes, runs `gh release create "$GITHUB_REF_NAME" --draft --verify-tag --title "LoadForge ${GITHUB_REF_NAME#v}" --notes-file notes.md artifacts/*` | `release.yml` job `publish` |
| The release is a draft. The notes say it is published by hand after hardware results are in `tests/hardware/` | `release.yml` notes; `packaging/README.md` "Make a release" step 4 |
| Repository is public, 0 releases, 0 tags | `gh api repos/ivoitovych/LoadForge/releases` and `/tags`, both empty, 2026-12-17 |
| `build` has passed on pull request events; `publish` and the tag check have never run | workflow run history (pull_request events only) |
| Repository-level Actions token permissions | not determined: `gh api .../actions/permissions/workflow` is refused by the proxy (403). The repository setting "Workflow permissions" would determine it |

Assets the draft carries, per architecture: static tarball, dynamic tarball, `.deb`; plus one merged `SHA256SUMS`. For two architectures that is 7 files. Names: `loadforge-VERSION-linux-ARCH-static.tar.gz`, `...-dynamic.tar.gz`, `loadforge_VERSION_ARCH.deb` (`packaging/README.md`).

## What is public at each step

| Step | Public? | Reversible? |
|---|---|---|
| Push tag `vX.Y.Z` | Yes. The tag is visible in the public repository at once | The tag can be deleted. Anyone who fetched it keeps it. Not checked: whether tag creation notifies anyone |
| `build` jobs | Run logs are public on a public repository; artifacts expire | Yes |
| `publish` creates a draft | No. A draft is visible to people with write access | Yes: delete the draft |
| Owner clicks "Publish release" | Yes: the release page, the assets, and notices to people watching releases (from general knowledge, not checked in GitHub documentation) | Can be edited back to draft or deleted, but copies and notices cannot be recalled |

The draft is already the safe step. What is irreversible is the tag push (partly) and the publish click.

## Options

| Option | What runs | Left behind | Cost | What it breaks or forecloses |
|---|---|---|---|---|
| A. Push a throwaway tag `v0.0.0-m2` | Everything: the tag glob, tag check, `publish`, `--verify-tag` | A public tag, and a draft, until deleted (`gh release delete v0.0.0-m2 --cleanup-tag --yes`) | None in code | A public tag exists for minutes; a later `v1.0.0` is unaffected. `v0.0.0-m2` matches the glob and equals what the binary prints today, so the check passes |
| B. Dispatch with an input that runs `publish` on an untagged draft, then deletes it | Merge, checksums, notes, `gh release create --draft`, asset upload, token permission; tag check against an input | Nothing public; the draft is deleted in the same job | A small workflow change (below) | The tag glob match and `--verify-tag` are not exercised |
| C. On a pull request, run `publish` steps with `gh release create` replaced by a listing | Download, merge, checksums, notes | Nothing | Medium: a second code path in `publish` | Does not exercise the token, `gh release create`, or asset upload; the rehearsal differs from the real job |
| D. Run the tag path in a private scratch repository the owner creates | Everything including the tag glob | A scratch repository | Owner's act, outside this repository | Proves the workflow file, not this repository's settings (token permissions may differ) |

## Recommendation

Option B, and keep A as the owner's optional last check. B leaves nothing public and is additive: a new input on `workflow_dispatch` that defaults to off, so every existing run is unchanged. It runs the parts that have never run and that can fail for reasons unrelated to the code: asset merge, `SHA256SUMS`, the `gh` call, the token's `contents: write` permission, upload of seven assets.

Strength: moderate. It rests on one belief not checked here: that `gh release create --draft` without an existing tag creates no tag until the draft is published (GitHub's documented behaviour for drafts, not tested). The first run of B tests it. If it does create a tag, the cleanup step `gh release delete --cleanup-tag` removes it and the page's conclusion drops to option A's profile.

### What changes in the workflow (brief, not done)

1. `workflow_dispatch` gets two inputs: `rehearse_publish` (boolean, default false) and `tag` (string, default `rehearsal-${{ github.run_id }}` , used as the release name only).
2. Define `rehearsal` as `github.event_name == 'workflow_dispatch' && inputs.rehearse_publish`.
3. The tag-check step and the `publish` job run when `startsWith(github.ref, 'refs/tags/v') || rehearsal`. For a rehearsal compare the binary's version to `v$(...)` only when the ref is a tag; for a rehearsal compare it to nothing and print the version.
4. In `publish`, for a rehearsal call `gh release create "$name" --draft --title ... --notes-file notes.md artifacts/*` without `--verify-tag`; then `gh release view "$name" --json assets --jq '.assets[].name'` and fail if the count is not 3 per architecture plus one `SHA256SUMS`.
5. A final step with `if: always() && rehearsal`: `gh release delete "$name" --cleanup-tag --yes`. A tag push never reaches this step.
6. Update `packaging/README.md` "Rehearsal" to say what dispatch with the input does and what it leaves unrehearsed.

Unverified: whether `gh workflow run --ref <branch>` accepts new inputs before the workflow change is on main. Dispatching needs a credential that may run workflows. The credential this work runs under cannot (it answers 403; JOURNAL §6), so the dispatch is the owner's act or needs a token with `actions: write`.

## What stays with the owner

| Item | Experiment that settles it |
|---|---|
| Repository setting "Workflow permissions" (does `contents: write` in the job work) | Run the rehearsal once. If `gh release create` returns 403, the setting is the cause |
| Whether to push the real tag and publish | Pure choice, after `tests/hardware/` results |

## The release commit as one change

The version has three sources. The release commit changes the first two and the documents.

| File | Change |
|---|---|
| `CMakeLists.txt` line 5 | `VERSION 0.0.0` to `VERSION 1.0.0` |
| `CMakeLists.txt` line 33 | `LOADFORGE_MILESTONE` default `"m2"` to `""`. `cmake/Version.cmake` then gives the bare `1.0.0`; `tests/tools/test_tooling.sh` already pins that case (lines 1449-1458) |
| `README.md` line 19, line 175 | Version row and sample output `0.0.0-m2` to `1.0.0` |
| `packaging/README.md` lines 80-84, 113 | Sample output and the sentence "the tree at this commit still says `0.0.0-m2`"; the Debian version is `1.0.0` |
| `docs/hardware-validation.md` line 161 | The rule about comparing a digest "only if the version string is `0.0.0-m2`" |
| `docs/ROADMAP.md` standing items, item 45 | State |

Test literals `0.0.0-m2a` (`tests/contracts/results/results_contract.hpp:53`) and `0.0.0-m3` (`tests/unit/controller/results/rich_run.hpp:41`) are fixed strings in fixtures, not the build's version; they stay. Not determined: whether the selftest digest depends on the version string. It would be settled by building with both versions and comparing `loadforge --selftest-digest`. Hardware results go into `tests/hardware/` in a separate commit; the tag is pushed on the release commit after they are in, as `packaging/README.md` step 3 says.
