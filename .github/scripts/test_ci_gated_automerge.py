#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

import importlib.util
import pathlib
import unittest
from unittest.mock import patch


SCRIPT = pathlib.Path(__file__).with_name("ci_gated_automerge.py")
SPEC = importlib.util.spec_from_file_location("ci_gated_automerge", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class AutoMergeGateTests(unittest.TestCase):
    def test_single_persistent_label_identifies_the_opt_in_actor(self):
        labels = [{"name": "bug"}, {"name": "ci-am-metux"}]
        self.assertEqual(MODULE.active_opt_in_actor(labels), "metux")

    def test_no_or_ambiguous_state_labels_fail_closed(self):
        self.assertIsNone(MODULE.active_opt_in_actor([]))
        self.assertIsNone(
            MODULE.active_opt_in_actor(
                [{"name": "ci-am-metux"}, {"name": "ci-am-someone"}]
            )
        )
        self.assertIsNone(MODULE.active_opt_in_actor([{"name": "ci-am-"}]))

    def test_comment_deletion_does_not_change_persistent_opt_in_state(self):
        labels = [{"name": "ci-am-metux"}]
        self.assertEqual(MODULE.active_opt_in_actor(labels), "metux")
        labels_after_comment_deletion = list(labels)
        self.assertEqual(
            MODULE.active_opt_in_actor(labels_after_comment_deletion), "metux"
        )

    def test_opt_in_is_read_from_pr_labels_not_comment_history(self):
        with patch.object(
            MODULE, "api_request", return_value=[{"name": "ci-am-metux"}]
        ) as request, patch.object(
            MODULE, "user_has_merge_permission", return_value=True
        ):
            self.assertTrue(MODULE.opt_in_is_active(4524))
            request.assert_called_once_with(
                "GET", "/issues/4524/labels?per_page=100"
            )

    def test_revoked_actor_permission_clears_the_persistent_opt_in(self):
        with patch.object(
            MODULE, "api_request", return_value=[{"name": "ci-am-former"}]
        ), patch.object(
            MODULE, "user_has_merge_permission", return_value=False
        ), patch.object(MODULE, "set_opt_in_state") as clear_state:
            self.assertFalse(MODULE.opt_in_is_active(4524))
            clear_state.assert_called_once_with(4524, False, "former")

    def test_enable_replaces_previous_actor_label(self):
        with patch.object(
            MODULE,
            "api_request",
            side_effect=[
                [{"name": "ci-am-old"}, {"name": "bug"}],
                {},
                {},  # Existing actor label.
                {},
            ],
        ) as request:
            MODULE.set_opt_in_state(4524, True, "new")
        self.assertEqual(
            [call.args[:2] for call in request.call_args_list],
            [
                ("GET", "/issues/4524/labels?per_page=100"),
                ("DELETE", "/issues/4524/labels/ci-am-old"),
                ("GET", "/labels/ci-am-new"),
                ("POST", "/issues/4524/labels"),
            ],
        )
        self.assertEqual(
            request.call_args_list[-1].args[2],
            {"labels": ["ci-am-new"]},
        )

    def test_cancel_removes_persistent_state_without_replaying_comments(self):
        with patch.object(
            MODULE,
            "api_request",
            side_effect=[
                [{"name": "ci-am-metux"}, {"name": "bug"}],
                {},
            ],
        ) as request:
            MODULE.set_opt_in_state(4524, False, "metux")
        self.assertEqual(request.call_count, 2)
        request.assert_any_call(
            "DELETE", "/issues/4524/labels/ci-am-metux"
        )

    def test_opt_in_actor_permission_is_rechecked(self):
        with patch.object(
            MODULE, "user_has_merge_permission", return_value=False
        ) as permission:
            actor = MODULE.active_opt_in_actor(
                [{"name": "ci-am-former-maintainer"}]
            )
            self.assertFalse(MODULE.user_has_merge_permission(actor))
            permission.assert_called_once_with("former-maintainer")

    def test_opt_in_label_is_normalized_and_namespaced(self):
        self.assertEqual(MODULE.opt_in_label("Metux"), "ci-am-metux")

    def test_only_merge_capable_roles_are_authorized(self):
        with patch.object(
            MODULE,
            "api_request",
            side_effect=[
                {"permission": "admin"},
                {"permission": "write"},
                {"permission": "read"},
                {"permission": "none"},
            ],
        ):
            self.assertTrue(MODULE.user_has_merge_permission("admin-user"))
            self.assertTrue(MODULE.user_has_merge_permission("maintainer-user"))
            self.assertFalse(MODULE.user_has_merge_permission("triage-user"))
            self.assertFalse(MODULE.user_has_merge_permission("outsider"))

    def test_not_found_means_no_merge_permission(self):
        with patch.object(
            MODULE, "api_request", side_effect=MODULE.ApiError("HTTP 404: not found")
        ):
            self.assertFalse(MODULE.user_has_merge_permission("outsider"))

    def test_no_legacy_status_contexts_do_not_block_ci(self):
        self.assertTrue(
            MODULE.legacy_statuses_are_green({"state": "pending", "statuses": []})[0]
        )

    def test_pending_legacy_status_context_blocks_ci(self):
        combined = {
            "state": "pending",
            "statuses": [{"context": "external-ci", "state": "pending"}],
        }
        self.assertFalse(MODULE.legacy_statuses_are_green(combined)[0])

    def test_successful_legacy_status_context_passes(self):
        combined = {
            "state": "success",
            "statuses": [{"context": "external-ci", "state": "success"}],
        }
        self.assertTrue(MODULE.legacy_statuses_are_green(combined)[0])

    def test_external_check_suite_resolves_associated_pr(self):
        previous = MODULE.EVENT_NAME
        MODULE.EVENT_NAME = "check_suite"
        event = {
            "check_suite": {
                "app": {"slug": "external-ci"},
                "pull_requests": [{"number": 4524}],
            }
        }
        try:
            self.assertEqual(MODULE.get_event_pr_numbers(event), [4524])
            event["check_suite"]["app"]["slug"] = "github-actions"
            self.assertEqual(MODULE.get_event_pr_numbers(event), [])
        finally:
            MODULE.EVENT_NAME = previous

    def test_external_check_suite_falls_back_to_head_sha_lookup(self):
        previous = MODULE.EVENT_NAME
        MODULE.EVENT_NAME = "check_suite"
        try:
            with patch.object(
                MODULE, "api_request", return_value=[{"number": 4524}]
            ) as request:
                self.assertEqual(
                    MODULE.get_event_pr_numbers({
                        "check_suite": {
                            "app": {"slug": "external-ci"},
                            "head_sha": "abc",
                        }
                    }),
                    [4524],
                )
                request.assert_called_once_with("GET", "/commits/abc/pulls")
        finally:
            MODULE.EVENT_NAME = previous

    def test_status_event_looks_up_associated_prs(self):
        previous = MODULE.EVENT_NAME
        MODULE.EVENT_NAME = "status"
        try:
            with patch.object(
                MODULE, "api_request", return_value=[{"number": 4524}]
            ) as request:
                self.assertEqual(
                    MODULE.get_event_pr_numbers({"sha": "abc"}),
                    [4524],
                )
                request.assert_called_once_with("GET", "/commits/abc/pulls")
        finally:
            MODULE.EVENT_NAME = previous

    def test_pull_request_target_event_resolves_the_pr_number(self):
        previous = MODULE.EVENT_NAME
        MODULE.EVENT_NAME = "pull_request_target"
        try:
            self.assertEqual(
                MODULE.get_event_pr_numbers({"pull_request": {"number": 4524}}),
                [4524],
            )
        finally:
            MODULE.EVENT_NAME = previous

    def test_foreign_architecture_workflow_is_not_part_of_the_merge_gate(self):
        self.assertEqual(MODULE.CI_WORKFLOWS, {"Build X servers"})
        runs = [
            {"name": "Build X servers", "head_sha": "abc", "event": "push",
             "head_branch": "master", "head_repository": {"full_name": "X11Libre/xserver"}},
            {"name": "Build foreign architectures", "head_sha": "abc", "event": "push",
             "head_branch": "master", "head_repository": {"full_name": "X11Libre/xserver"}},
        ]
        selected = MODULE.matching_ci_runs(runs, "abc", "push", "master")
        self.assertEqual([run["name"] for run in selected], ["Build X servers"])

    def test_only_xserver_push_and_pr_runs_are_required_on_protected_branches(self):
        self.assertEqual(MODULE.ci_events_for_branch("master"), ("push", "pull_request"))
        self.assertEqual(MODULE.ci_events_for_branch("release/25.0"), ("push", "pull_request"))
        self.assertEqual(MODULE.ci_events_for_branch("qemu/topic"), ("push", "pull_request"))
        self.assertEqual(MODULE.ci_events_for_branch("feature/topic"), ("pull_request",))

    def test_skipped_jobs_are_allowed_but_failures_are_not(self):
        jobs = [
            {"name": "build", "status": "completed", "conclusion": "success"},
            {"name": "optional", "status": "completed", "conclusion": "skipped"},
        ]
        self.assertTrue(MODULE.jobs_are_green(jobs)[0])
        self.assertTrue(MODULE.jobs_are_green(jobs, ("build",))[0])
        self.assertFalse(MODULE.jobs_are_green(jobs, ("optional", "missing"))[0])
        jobs.append(
            {"name": "regression", "status": "completed", "conclusion": "failure"}
        )
        self.assertFalse(MODULE.jobs_are_green(jobs)[0])

    def test_all_skipped_jobs_are_not_a_green_ci_run(self):
        jobs = [
            {"name": "optional", "status": "completed", "conclusion": "skipped"},
        ]
        self.assertFalse(MODULE.jobs_are_green(jobs)[0])

    def test_incomplete_jobs_are_not_green(self):
        jobs = [
            {"name": "build", "status": "in_progress", "conclusion": None},
        ]
        self.assertFalse(MODULE.jobs_are_green(jobs)[0])

    def test_latest_run_is_selected_per_workflow(self):
        runs = [
            {
                "id": 10,
                "workflow_id": 1,
                "created_at": "2026-12-09T10:00:00Z",
                "run_attempt": 1,
            },
            {
                "id": 11,
                "workflow_id": 1,
                "created_at": "2026-12-09T10:01:00Z",
                "run_attempt": 1,
            },
            {
                "id": 12,
                "workflow_id": 2,
                "created_at": "2026-12-09T10:02:00Z",
                "run_attempt": 1,
            },
        ]
        selected = {run["workflow_id"]: run for run in MODULE.latest_runs_by_workflow(runs)}
        self.assertEqual(selected[1]["id"], 11)
        self.assertEqual(selected[2]["id"], 12)

    def test_pr_association_is_exact(self):
        run = {
            "pull_requests": [
                {
                    "number": 45,
                    "head": {"sha": "abc"},
                    "base": {"sha": "def"},
                }
            ]
        }
        self.assertEqual(MODULE.pr_association(run, 45)["base"]["sha"], "def")
        self.assertIsNone(MODULE.pr_association(run, 46))

    def test_fork_and_draft_prs_are_rejected(self):
        pr = {
            "state": "open",
            "draft": False,
            "base": {"ref": "master"},
            "head": {"repo": {"full_name": "X11Libre/xserver"}},
            "mergeable": True,
        }
        self.assertTrue(MODULE.current_pr_is_eligible(pr)[0])
        pr["head"]["repo"]["full_name"] = "contributor/xserver"
        self.assertFalse(MODULE.current_pr_is_eligible(pr)[0])
        pr["head"]["repo"]["full_name"] = "X11Libre/xserver"
        pr["draft"] = True
        self.assertFalse(MODULE.current_pr_is_eligible(pr)[0])
        pr["draft"] = False
        pr["mergeable_state"] = "behind"
        self.assertFalse(MODULE.current_pr_is_eligible(pr)[0])

    def test_feature_branch_ci_uses_only_the_complete_pr_build(self):
        head_sha = "head-sha"
        base_sha = "base-sha"
        pr = {
            "number": 4561,
            "head": {"sha": head_sha, "ref": "feature/topic"},
            "base": {"sha": base_sha, "ref": "master"},
        }
        runs = [{
            "id": 2,
            "name": "Build X servers",
            "workflow_id": 10,
            "head_sha": head_sha,
            "head_branch": "feature/topic",
            "head_repository": {"full_name": MODULE.REPO},
            "event": "pull_request",
            "status": "completed",
            "conclusion": "success",
            "pull_requests": [{
                "number": 4561,
                "head": {"sha": head_sha},
                "base": {"sha": base_sha},
            }],
        }]

        def fake_get_pages(path, key):
            if path.startswith("/actions/runs?"):
                self.assertIn("event=pull_request", path)
                return runs
            if path.endswith("/jobs?filter=latest"):
                return [
                    {"name": "xserver-build-ubuntu", "status": "completed", "conclusion": "success"},
                    {"name": "abi-changes-check", "status": "completed", "conclusion": "success"},
                    {"name": "Check Signed-Off-By", "status": "completed", "conclusion": "success"},
                    {"name": "Test CI-gated auto-merge", "status": "completed", "conclusion": "success"},
                ]
            if path.endswith("/check-runs"):
                return []
            self.fail(f"Unexpected paginated API request: {path}")

        def fake_api_request(method, path, body=None):
            if path == "/git/ref/heads/master":
                return {"object": {"sha": base_sha}}
            if path == "/pulls/4561/files?per_page=100&page=1":
                return []
            if path == f"/commits/{head_sha}/status":
                return {"state": "pending", "statuses": []}
            self.fail(f"Unexpected API request: {method} {path}")

        with patch.object(MODULE, "api_get_pages", side_effect=fake_get_pages), patch.object(
            MODULE, "api_request", side_effect=fake_api_request
        ):
            self.assertTrue(MODULE.check_ci(pr)[0])

    def test_ci_rejects_a_pr_base_snapshot_older_than_the_live_branch(self):
        pr = {
            "number": 4562,
            "head": {"sha": "head-sha", "ref": "feature/topic"},
            "base": {"sha": "old-base-sha", "ref": "master"},
        }
        with patch.object(
            MODULE,
            "api_request",
            return_value={"object": {"sha": "new-base-sha"}},
        ) as request:
            green, reason = MODULE.check_ci(pr)
        self.assertFalse(green)
        self.assertIn("master is now new-base-sha", reason)
        request.assert_called_once_with("GET", "/git/ref/heads/master")

    def test_pr_changes_automerge_logic_only_for_relevant_paths(self):
        with patch.object(
            MODULE,
            "api_request",
            return_value=[{"filename": ".github/scripts/ci_gated_automerge.py"}],
        ):
            self.assertTrue(MODULE.pr_changes_automerge_logic(4723))

        with patch.object(
            MODULE,
            "api_request",
            return_value=[{"filename": ".github/CI_AUTOMERGE.md"}],
        ):
            self.assertFalse(MODULE.pr_changes_automerge_logic(4723))

    def test_pr_changes_automerge_logic_checks_renamed_paths_and_all_pages(self):
        first_page = [
            {"filename": f"src/file-{index}.c"}
            for index in range(MODULE.PAGE_SIZE)
        ]
        with patch.object(
            MODULE,
            "api_request",
            side_effect=[
                first_page,
                [{"filename": "new/path", "previous_filename": ".github/workflows/build-xserver.yml"}],
            ],
        ) as request:
            self.assertTrue(MODULE.pr_changes_automerge_logic(4723))
        self.assertEqual(request.call_count, 2)

    def test_logic_changes_require_the_automerge_unit_test_job(self):
        jobs = [
            {"name": "xserver-build-ubuntu", "status": "completed", "conclusion": "success"},
            {"name": "Test CI-gated auto-merge", "status": "completed", "conclusion": "skipped"},
        ]
        self.assertFalse(
            MODULE.jobs_are_green(jobs, ("Test CI-gated auto-merge",))[0]
        )
        jobs[-1]["conclusion"] = "success"
        self.assertTrue(
            MODULE.jobs_are_green(jobs, ("Test CI-gated auto-merge",))[0]
        )

    def test_only_protected_branches_require_a_push_build(self):
        self.assertEqual(MODULE.ci_events_for_branch("feature/topic"), ("pull_request",))
        self.assertEqual(
            MODULE.ci_events_for_branch("master"),
            ("push", "pull_request"),
        )
        self.assertEqual(
            MODULE.ci_events_for_branch("release/25.0"),
            ("push", "pull_request"),
        )
        self.assertEqual(
            MODULE.ci_events_for_branch("qemu/topic"),
            ("push", "pull_request"),
        )

    def test_manual_unit_test_workflow_is_not_part_of_merge_gate(self):
        self.assertNotIn("Test CI-gated auto-merge", MODULE.CI_WORKFLOWS)

    def test_reconciliation_finds_only_open_opted_in_prs_across_pages(self):
        first_page = [
            {"number": 4524, "labels": [{"name": "ci-am-metux"}]},
            *[
                {"number": 4525 + index, "labels": [{"name": "bug-fix"}]}
                for index in range(MODULE.PAGE_SIZE - 1)
            ],
        ]
        with patch.object(
            MODULE,
            "api_request",
            side_effect=[
                first_page,
                [{"number": 4624, "labels": [{"name": "ci-am-maintainer"}]}],
            ],
        ) as request:
            self.assertEqual(MODULE.opted_in_pr_numbers(), [4524, 4624])
        self.assertEqual(request.call_count, 2)
        self.assertEqual(
            request.call_args_list[0].args[1],
            "/pulls?state=open&per_page=100&page=1",
        )
        self.assertEqual(
            request.call_args_list[1].args[1],
            "/pulls?state=open&per_page=100&page=2",
        )

    def test_schedule_and_manual_dispatch_reconcile_opted_in_prs(self):
        previous = MODULE.EVENT_NAME
        try:
            with patch.object(
                MODULE, "opted_in_pr_numbers", return_value=[4524, 4526]
            ) as reconcile:
                for event_name in ("schedule", "workflow_dispatch"):
                    MODULE.EVENT_NAME = event_name
                    self.assertEqual(
                        MODULE.get_event_pr_numbers({}), [4524, 4526]
                    )
                self.assertEqual(reconcile.call_count, 2)
        finally:
            MODULE.EVENT_NAME = previous

    def test_automerge_workflow_ignores_non_actionable_pr_events(self):
        workflow = SCRIPT.parent.parent / "workflows" / "ci-gated-automerge.yml"
        content = workflow.read_text(encoding="utf-8")
        self.assertNotIn("synchronize", content)
        self.assertIn("types: [opened, reopened, ready_for_review, edited]", content)
        self.assertIn("github.event.action != 'edited'", content)
        self.assertIn("github.event.changes.base", content)
        self.assertIn("types: [success]", content)
        self.assertIn("workflow_run:", content)
        self.assertIn("types: [completed]", content)
        self.assertIn("schedule:", content)
        self.assertIn("workflow_dispatch:", content)
        self.assertIn("github.event.workflow_run.id", content)
        self.assertIn("ci-gated-automerge-${{ github.event_name }}-", content)
        self.assertIn("github.event.comment.body == '/ci-automerge'", content)
        self.assertIn("github.event.comment.body == '/ci-automerge cancel'", content)
        self.assertNotIn("github.event.workflow_run.head_branch ||", content)


if __name__ == "__main__":
    unittest.main()
