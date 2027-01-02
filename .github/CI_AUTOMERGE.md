# CI-gated auto-merge

This is a deliberately separate merge path. It does not add required status
checks or change branch protection, so it does not block a maintainer from
merging a PR manually.

## Opt in and opt out

Any repository collaborator whose effective repository permission allows
merging (`write`, `maintain`, or `admin`) can post this exact comment on an
open PR. GitHub reports `maintain` as the legacy `write` permission; `triage`
and read-only access are not sufficient. The workflow checks the current
permission through GitHub's collaborator-permission API both when accepting a
command and when evaluating the stored opt-in, so revoked access does not
leave an active authorization behind.

```
/ci-automerge
```

To cancel:

```
/ci-automerge cancel
```

A command is accepted only from a collaborator whose current
repository permission allows merging. The workflow records the resulting
state on the PR using an internal label of the form `ci-am-<login>`.
The evaluator checks that exactly one such label exists and rechecks that
actor's current merge permission before every merge attempt. If that permission
has been revoked, the stored state is cleared. A later command from another
authorized collaborator replaces the previous actor; `cancel` removes the
state label.

The label is the durable state, not the comment history. Deleting an enable or
cancel comment therefore has no effect, and deleting a cancel comment cannot
reactivate an older enable command. Do not manually add, remove, or edit
`ci-am-*` labels; use the commands so the actor and authorization are tracked.

Do not use GitHub's native per-PR **Enable auto-merge** control as a substitute:
native auto-merge is not governed by this gate and could merge as soon as the
repository's existing merge requirements allow it.

## Merge gate

The workflow waits only for **Build X servers** runs on the exact PR head SHA.
On `master`, `release/*`, and `qemu/*` head branches, both the `push` and
`pull_request` runs must exist and succeed; on ordinary feature branches, the
`pull_request` run is sufficient. The same-repository `pull_request` run
skips duplicate build jobs. **Build foreign architectures** (including its
Arch package build) is a push-only supplementary workflow and is deliberately
not part of the auto-merge gate.

Every selected workflow run must conclude successfully, and every job must
be completed with `success` or `skipped`; each run must contain at least one
successful job. The Build X servers push run must pass `xserver-build-ubuntu`
and `abi-changes-check`; its PR run must pass `Check Signed-Off-By`. Legacy
commit statuses and non-GitHub-Actions check runs must be successful.
Scheduled workflows and the manually dispatched auto-merge unit-test
workflow are not considered CI for a PR.

The gate rejects draft PRs, fork PRs, non-`master` targets, and PR base snapshots
that do not match the live target-branch ref. It also requires each CI run's
associated base SHA to match that PR base, and rejects branches that GitHub
reports as behind, changed head SHAs,
failed/cancelled/incomplete jobs, and PRs that GitHub does not currently
report as mergeable. It uses the REST merge API with the exact
head SHA and `merge_method: rebase`.

The workflow is triggered by CI completion, external check-suite/status updates,
PR lifecycle events, and PR comments. A scheduled hourly reconciliation and a
manual `workflow_dispatch` sweep also reevaluate every open PR carrying exactly
one `ci-am-*` opt-in label. These sweeps recover opted-in PRs when an event was
missed or the workflow was temporarily unavailable. Concurrency is scoped by event type and PR; workflow-run events without a PR
association use the unique upstream run ID. Unrelated event types therefore
cannot replace one another's pending evaluation, and ordinary PR comments do
not enter the evaluator's concurrency group. External
providers are observed through
`check_suite.completed` rather than every individual `check_run.completed`;
GitHub Actions check suites are ignored because the required internal CI is
handled through `workflow_run`. Opting in after CI has finished is
supported, and a previously opted-in PR is reevaluated after synchronization
or when it is marked ready for review. The lifecycle hook uses
`pull_request_target`, checks out only the default branch, and never executes
or checks out PR code. If the base branch moves after the CI runs were created,
update the PR branch and let CI run again.

## Maintenance

The unit tests for the auto-merge implementation are available through the
manual **Test CI-gated auto-merge** workflow (`workflow_dispatch`). The
**CI-gated auto-merge** workflow itself can be dispatched manually to reconcile
all currently opted-in PRs immediately; otherwise it performs that sweep
hourly. PR builds also run the **Test CI-gated auto-merge** job when the
implementation, its tests, or the workflow definitions that own the test jobs
change. A lightweight
scope-check job runs on each PR; the test job is skipped for unrelated changes.
The evaluator requires the test job to succeed only when one of those paths
changed, so a skipped test does not block unrelated PRs.
The cleanup workflow retains failed and startup-failed automation runs for
diagnosis, while deleting successful, skipped, cancelled, neutral, stale,
timed-out, and action-required runs during its nightly pass.

When adding another workflow that is part of PR CI, add its exact name both
to the `workflow_run.workflows` list in
`.github/workflows/ci-gated-automerge.yml` and to `CI_WORKFLOWS` in
`.github/scripts/ci_gated_automerge.py`. The evaluator discovers and checks
all `push` and `pull_request` runs for the exact head SHA.
