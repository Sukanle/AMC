---
name: release-branch-model
description: Maintain the AMC release topology across main, devel and version tags. Use when committing, tagging, preparing a release, rewriting history, or deciding whether a change belongs on main or devel.
---

# Release Branch Model

## Objective

Keep the release line and the development line separate and predictable:

- `main` is a clean **release snapshot** line: one commit per version, no development history.
- `devel` is the only **development** line: every commit, phase or fix lives here.
- Every version tag points at a release commit on `main`, never at a development commit.

`main` and `devel` are intentionally **unrelated histories** (no common ancestor, no merge commits between them).

## Topology

```
main (independent release line)          devel (full development history)
* release: v0.4.0   (tag v0.4.0)         * fix(...)                 <- devel tip
* release: v0.3.3   (tag v0.3.3)         * feat(...)
* release: v0.3.2   (tag v0.3.2)         * phase commits (optional)
* release: v0.3.1   (tag v0.3.1)         * ...
* release: v0.3.0   (tag v0.3.0)         * (root)
```

The two lines share no commit; `main` only copies the **tree** of `devel` at release time.

## Invariants

1. `main` contains only release commits, one per version, with subject `release: vX.Y.Z`.
2. Each version tag is an annotated tag on the matching release commit of `main`.
3. Version tags never point at a `devel` commit and never at a merge commit.
4. `devel` keeps the complete development history; never squash `main` into `devel` or `devel` into `main`.
5. `main` and `devel` must have **no merge base**: `git merge-base main devel` exits non-zero.
6. Right after a release, `git diff main devel` is empty: the release snapshot carries exactly the devel tree.
7. Do not put release-version wording in non-release subjects (avoid `... finish the v0.4.0 release ...` on `devel`); tooling and humans use the subject to identify the release commit.
8. Rewriting `devel` is allowed (for example, compressing a cycle into phase commits) but must preserve the tree; descendants get new SHAs, so re-check the release snapshot afterwards.
9. Never retarget an older tag as a side effect of a release. Only the new version gets a new tag.
10. Historical exceptions (for example old `release: v0.3.1` commits inside `devel`) stay as they are; do not rewrite history only to normalize them.

## Tag Rules

- Annotated tag, message `release: vX.Y.Z`.
- The tag's peeled commit equals the `main` release commit: `git rev-parse vX.Y.Z^{commit}`.
- Exactly one tag may point at a given release commit; do not leave a second commit with the same release subject reachable from `main`.

## Release Procedure

1. Finish development on `devel`:
   - bump `include/SKL/AMC/Version.h` and `CHANGELOG.md` / `CHANGELOG_ZH.md`;
   - make sure the worktree is clean and the tree builds.
2. Create the release snapshot on `main` (current timestamp, so it is the newest commit):

   ```bash
   # run with the working tree clean; HEAD may stay on devel
   tree=$(git rev-parse devel^{tree})
   new=$(git commit-tree "$tree" -p "$(git rev-parse main)" -m "release: vX.Y.Z")
   git update-ref refs/heads/main "$new"
   git tag -a "vX.Y.Z" "$new" -m "release: vX.Y.Z"
   ```

3. Verify before pushing:

   ```bash
   git log --first-parent --oneline main   # only release commits
   git diff main devel                     # empty
   test -z "$(git merge-base main devel)"  # unrelated histories
   git rev-parse "vX.Y.Z^{commit}"         # equals the snapshot commit
   ```

4. Push only what changed:

   ```bash
   git push origin main refs/tags/vX.Y.Z
   # add --force only when main/tags were rewritten
   ```

`devel` is never pushed as part of a release; it is pushed on its own when development moves.

## Viewing the Topology

`--graph` implies `topo-order` by default, which prints each line in full. Use date order to see the two lines interleaved the way the release history is drawn:

```bash
git log --oneline --graph --decorate --date-order main devel
```

Release commits keep the timestamp of their release, so `v0.3.x` tags appear at their historical depth and the newest release sits at the top.

## Rewriting devel

- Compress a development cycle into phase commits only if the final tree is unchanged; verify with `git diff <old-tip> <new-tip>`.
- After a rewrite, re-run the release snapshot step so `main` matches the new `devel` tree.
- Rewrites change SHAs; announce them and force-push the branch explicitly (`git push --force origin devel`). Never force-push `main`/tags implicitly through `--all` or `--tags`.
- Preserve commit subjects that are not release markers; only rewrite messages when they create real ambiguity.

## Checklist

- [ ] Change belongs to `devel`, not `main`.
- [ ] `main` still has exactly one commit per version, subjects `release: vX.Y.Z`.
- [ ] Every tag points at its release commit on `main`.
- [ ] `git diff main devel` is empty after a release.
- [ ] `git merge-base main devel` fails (no shared history).
- [ ] No non-release commit subject claims a release version.
- [ ] Force-push used only for rewritten refs, and only the affected refs.
