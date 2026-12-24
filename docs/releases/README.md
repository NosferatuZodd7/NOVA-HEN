# Test builds

Every release of the NOVA Runtime is a test build: a tag `v<version>-dev.<N>` (for example `v0.1.0-dev.1`), always
published as a **pre-release**. `<version>` is the version in `CMakeLists.txt`; `<N>` starts at 1 and is never used
twice, because an app remembers the files of a tag it has downloaded. Any other tag is refused.

`.github/workflows/release.yml` makes them, started by hand. Without a version it is a dry run, on any branch: it shows
the notes in the run's summary and publishes nothing. With a version it publishes, and only when all of this is true;
otherwise the run stops with the reason:

1. it runs on the default branch, and the full CI passes on that commit;
2. the repository variable `NOVA_PUBLISH_RELEASES` is `true`;
3. no tag and no release (not even a draft) has that version: a build never takes the place of another;
4. the Environment `release` exists with a required reviewer, and the reviewer approves the run.

Nobody pushes a tag. GitHub makes it with the release, after the approval, on the commit that was built.

Published: `v0.1.0-dev.1` and `v0.1.0-dev.2`. A later one is published only if it is on the repository's **Releases**
page; until its approval a version named in these documents may exist only as a commit.

The ELFs announce that version, without the `v`, as `bridge_release` (NOVA-SDK PROTOCOL.md §4.3; first in
`v0.1.0-dev.3`: `v0.1.0-dev.1` and `v0.1.0-dev.2` do not send it). `bridge_version` stays `<version>`, which the
published apps compare with the manifest. Any other build, a dry run included, announces `<version>-local`. CMake takes
the number (`NOVA_HEN_RELEASE`) only when `GITHUB_WORKFLOW_REF` is this workflow, and `make-release.sh` refuses an ELF
that announces anything but the tag. This guards against mistakes, not against someone who edits the source: only the
SHA-256 of a release's files says that a file is that release.

Files: `nova-hen-ps4.elf`, `nova-hen-ps5.elf`, their `.sha256`, `nova-hen-manifest.json` (tag, version, commits,
NOVA-SDK protocol version, and each ELF's size and SHA-256, for apps to read) and the licences.

The names of the buttons below are the ones in GitHub's documentation, read on 2026-12-23.

## Once: settings (owner only)

The Environment:

1. On the repository's page: **Settings**, then **Environments** in the left sidebar, then **New environment**.
2. Name it `release` and click **Configure environment**.
3. Select **Required reviewers**, enter your own account, and click **Save protection rules**. Leave **Prevent
   self-review** off if the runs are started with your account: with it on, you could not approve your own run. Leave
   **Deployment branches and tags** on **No restriction**, or allow the default branch. Turn **Allow administrators to
   bypass configured protection rules** off, so that nothing is published without the review.

The variable, only after the Environment exists:

1. **Settings**, then **Secrets and variables** in the sidebar, then **Actions**, then the **Variables** tab.
2. **New repository variable**; **Name** `NOVA_PUBLISH_RELEASES`, **Value** `true`; **Add variable**. Not a variable of
   the Environment: that one would win over this switch in the job that publishes.

## Each test build

1. The commit is on GitHub and all its checks are green (the commit message check is not part of the release run). If it
   was tested on a console, its results are committed as `docs/releases/<tag>.md` (from [TEMPLATE.md](TEMPLATE.md));
   without that file the notes say "Not tested on hardware".
2. **Actions**, then **release** in the left sidebar, then **Run workflow**. Optional rehearsal: leave the version empty.
   To publish: keep the default branch, type the version (`v0.1.0-dev.1`), **Run workflow**. Do not use **Draft a new
   release** and do not push the tag: a tag that exists is refused.
3. When the run asks for a review, read its summary, then click **Review deployments**, select `release`, and click
   **Approve and deploy**. A run waits at most 30 days. If the default branch's workflows changed meanwhile, GitHub may
   refuse to make the tag on the older commit: nothing is published, start a new run. While a run waits, later runs on
   the same branch wait behind it, dry runs too: approve or reject it first.
4. The pre-release is under **Releases** on the repository's page.

## To stop

- A run that waits for approval: **Review deployments**, select `release`, **Reject**. Nothing is published.
- A run in progress: open it under **Actions** and click **Cancel workflow**. Cancelled while publishing, it can leave
  a draft under **Releases**: delete it, never publish it by hand. Until then that version is refused.
- All publishing: in the **Variables** tab above, delete `NOVA_PUBLISH_RELEASES` or set it to anything but `true`.
  A version asked for is then refused. Reject a run that already waits for approval too. Deleting the Environment is not
  the way: GitHub makes it again, without the reviewer, when a job names it (the run then stops by itself).
- A test build already published: **Releases**, the bin icon next to it, **Delete this release**. The tag stays, and
  must: the next build takes the next `<N>`. Copies already downloaded are not affected.
