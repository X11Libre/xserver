#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
"""Merge opted-in Xserver PRs only after all exact-head CI runs are green."""

import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request


REPO = os.environ.get("GITHUB_REPOSITORY", "X11Libre/xserver")
API_ROOT = os.environ.get("GITHUB_API_URL", "https://api.github.com").rstrip("/")
TOKEN = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
EVENT_NAME = os.environ.get("GITHUB_EVENT_NAME", "")
EVENT_PATH = os.environ.get("GITHUB_EVENT_PATH", "")
MERGE_PERMISSIONS = {"admin", "write"}
OPT_IN_COMMAND = "/ci-automerge"
OPT_OUT_COMMAND = "/ci-automerge cancel"
DEFAULT_BRANCH = "master"
CI_WORKFLOWS = {"Build X servers"}
REQUIRED_WORKFLOW = "Build X servers"
CI_EVENTS = ("push", "pull_request")
AUTO_MERGE_TEST_PATHS = {
    ".github/scripts/ci_gated_automerge.py",
    ".github/scripts/test_ci_gated_automerge.py",
    ".github/workflows/build-xserver.yml",
    ".github/workflows/ci-gated-automerge.yml",
    ".github/workflows/test-ci-gated-automerge.yml",
}
OPT_IN_LABEL_PREFIX = "ci-am-"
PAGE_SIZE = 100


class ApiError(RuntimeError):
    pass


def log(message):
    print(message, flush=True)


def api_request(method, path, body=None):
    if not TOKEN:
        raise ApiError("GITHUB_TOKEN is unavailable")
    url = API_ROOT + "/repos/" + REPO + path
    headers = {
        "Accept": "application/vnd.github+json",
        "Authorization": "Bearer " + TOKEN,
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "xserver-ci-gated-automerge",
    }
    data = None
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    request = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            payload = response.read()
    except urllib.error.HTTPError as error:
        detail = error.read().decode("utf-8", "replace")
        raise ApiError(f"GitHub API {method} {path}: HTTP {error.code}: {detail}") from error
    except urllib.error.URLError as error:
        raise ApiError(f"GitHub API {method} {path}: {error}") from error
    if not payload:
        return {}
    return json.loads(payload.decode("utf-8"))


def api_get_pages(path, key):
    items = []
    page = 1
    while True:
        separator = "&" if "?" in path else "?"
        result = api_request(
            "GET", f"{path}{separator}per_page={PAGE_SIZE}&page={page}"
        )
        batch = result.get(key, [])
        items.extend(batch)
        if len(batch) < PAGE_SIZE:
            return items
        page += 1


def user_has_merge_permission(username):
    if not username:
        return False
    encoded_username = urllib.parse.quote(username, safe="")
    try:
        result = api_request(
            "GET", f"/collaborators/{encoded_username}/permission"
        )
    except ApiError as error:
        if "HTTP 404:" in str(error):
            return False
        raise
    permission = result.get("permission")
    return permission in MERGE_PERMISSIONS


def opt_in_label(username):
    return OPT_IN_LABEL_PREFIX + username.lower()


def active_opt_in_actor(labels):
    actors = [
        label.get("name", "")[len(OPT_IN_LABEL_PREFIX):]
        for label in labels
        if label.get("name", "").startswith(OPT_IN_LABEL_PREFIX)
    ]
    if len(actors) != 1 or not actors[0]:
        return None
    return actors[0]


def ensure_opt_in_label(username):
    name = opt_in_label(username)
    encoded_name = urllib.parse.quote(name, safe="")
    try:
        api_request("GET", f"/labels/{encoded_name}")
        return
    except ApiError as error:
        if "HTTP 404:" not in str(error):
            raise

    try:
        api_request(
            "POST",
            "/labels",
            {
                "name": name,
                "color": "5319e7",
                "description": "Internal CI-gated auto-merge opt-in state",
            },
        )
    except ApiError as error:
        # Another PR may concurrently create the same per-actor label.
        if "HTTP 422:" not in str(error):
            raise
        api_request("GET", f"/labels/{encoded_name}")


def set_opt_in_state(pr_number, enabled, username):
    labels = api_request(
        "GET", f"/issues/{pr_number}/labels?per_page={PAGE_SIZE}"
    )
    old_state_labels = [
        label["name"] for label in labels
        if label.get("name", "").startswith(OPT_IN_LABEL_PREFIX)
    ]
    for name in old_state_labels:
        encoded_name = urllib.parse.quote(name, safe="")
        api_request("DELETE", f"/issues/{pr_number}/labels/{encoded_name}")

    if enabled:
        ensure_opt_in_label(username)
        api_request(
            "POST",
            f"/issues/{pr_number}/labels",
            {"labels": [opt_in_label(username)]},
        )
        log(f"Enabled CI-gated auto-merge for PR #{pr_number} by {username}")
    else:
        log(f"Cancelled CI-gated auto-merge for PR #{pr_number}")


def opt_in_is_active(pr_number):
    labels = api_request(
        "GET", f"/issues/{pr_number}/labels?per_page={PAGE_SIZE}"
    )
    actor = active_opt_in_actor(labels)
    if not actor:
        return False
    if not user_has_merge_permission(actor):
        # Revoked merge permission permanently invalidates this opt-in.
        set_opt_in_state(pr_number, False, actor)
        return False
    return True


def latest_runs_by_workflow(runs):
    selected = {}
    for run in runs:
        workflow_id = run.get("workflow_id")
        if workflow_id is None:
            continue
        key = str(workflow_id)
        ordering = (
            run.get("created_at", ""),
            run.get("run_attempt", 1),
            run.get("id", 0),
        )
        previous = selected.get(key)
        if previous is None:
            selected[key] = run
            continue
        previous_ordering = (
            previous.get("created_at", ""),
            previous.get("run_attempt", 1),
            previous.get("id", 0),
        )
        if ordering > previous_ordering:
            selected[key] = run
    return list(selected.values())


def matching_ci_runs(runs, sha, event_name, branch):
    return [
        run for run in runs
        if run.get("name") in CI_WORKFLOWS
        and run.get("head_sha") == sha
        and run.get("event") == event_name
        and run.get("head_branch") == branch
        and (run.get("head_repository") or {}).get("full_name") == REPO
    ]


def ci_events_for_branch(branch):
    if branch == "master" or branch.startswith(("release/", "qemu/")):
        return ("push", "pull_request")
    return ("pull_request",)


def jobs_are_green(jobs, required_names=()):
    if not jobs:
        return False, "workflow run returned no jobs"
    successful = set()
    for job in jobs:
        name = job.get("name", "<unnamed>")
        if job.get("status") != "completed":
            return False, f"job {name} is {job.get('status')}"
        if job.get("conclusion") == "success":
            successful.add(name)
        elif job.get("conclusion") != "skipped":
            return False, f"job {name} concluded {job.get('conclusion')}"
    if not successful:
        return False, "workflow run had no successful jobs"
    for name in required_names:
        if name not in successful:
            return False, f"required job {name} did not succeed"
    return True, "all jobs completed successfully or were intentionally skipped"


def pr_association(run, pr_number):
    for association in (run.get("pull_requests") or []):
        if association.get("number") == pr_number:
            return association
    return None


def opted_in_pr_numbers():
    numbers = []
    page = 1
    while True:
        prs = api_request(
            "GET",
            f"/pulls?state=open&per_page={PAGE_SIZE}&page={page}",
        )
        if not isinstance(prs, list):
            raise ApiError("GitHub returned an invalid open pull request list")
        numbers.extend(
            pr["number"]
            for pr in prs
            if active_opt_in_actor(pr.get("labels", []))
        )
        if len(prs) < PAGE_SIZE:
            return sorted(numbers)
        page += 1


def get_event_pr_numbers(event):
    if EVENT_NAME in ("schedule", "workflow_dispatch"):
        return opted_in_pr_numbers()
    if EVENT_NAME == "issue_comment":
        issue = event.get("issue", {})
        if issue.get("pull_request"):
            return [issue.get("number")]
        return []
    if EVENT_NAME == "pull_request_target":
        number = event.get("pull_request", {}).get("number")
        return [number] if number is not None else []
    if EVENT_NAME == "check_suite":
        suite = event.get("check_suite", {})
        if (suite.get("app") or {}).get("slug") == "github-actions":
            return []
        numbers = {
            association.get("number")
            for association in (suite.get("pull_requests") or [])
            if association.get("number") is not None
        }
        if not numbers and suite.get("head_sha"):
            prs = api_request("GET", f"/commits/{suite['head_sha']}/pulls")
            numbers = {pr.get("number") for pr in prs if pr.get("number") is not None}
        return sorted(numbers)
    if EVENT_NAME == "status":
        sha = event.get("sha")
        if not sha:
            return []
        prs = api_request("GET", f"/commits/{sha}/pulls")
        return sorted({pr.get("number") for pr in prs if pr.get("number") is not None})
    if EVENT_NAME != "workflow_run":
        return []
    run = event.get("workflow_run", {})
    if run.get("name") not in CI_WORKFLOWS:
        return []
    if run.get("event") not in CI_EVENTS:
        return []
    if (run.get("head_repository") or {}).get("full_name") != REPO:
        return []
    numbers = {
        association.get("number")
        for association in (run.get("pull_requests") or [])
        if association.get("number") is not None
    }
    if not numbers and run.get("head_sha") and run.get("head_branch") != DEFAULT_BRANCH:
        prs = api_request("GET", f"/commits/{run['head_sha']}/pulls")
        numbers = {pr.get("number") for pr in prs if pr.get("number") is not None}
    return sorted(numbers)


def current_pr_is_eligible(pr):
    if pr.get("state") != "open":
        return False, "PR is not open"
    if pr.get("draft"):
        return False, "PR is still a draft"
    if pr.get("base", {}).get("ref") != DEFAULT_BRANCH:
        return False, f"base branch is not {DEFAULT_BRANCH}"
    if (pr.get("head", {}).get("repo") or {}).get("full_name") != REPO:
        return False, "fork PRs are not eligible for automatic merging"
    if pr.get("mergeable") is not True:
        return False, f"GitHub reports mergeable={pr.get('mergeable')!r}"
    mergeable_state = pr.get("mergeable_state")
    if mergeable_state in ("behind", "dirty", "blocked", "draft", "unknown"):
        return False, f"GitHub reports mergeable_state={mergeable_state!r}"
    return True, "PR is eligible"


def legacy_statuses_are_green(combined):
    statuses = combined.get("statuses", [])
    if not statuses:
        return True, "no legacy commit statuses are configured"
    if combined.get("state") != "success":
        return False, f"combined commit status is {combined.get('state')}"
    for status in statuses:
        if status.get("state") != "success":
            return False, (
                f"commit status {status.get('context', '<unnamed>')} is "
                f"{status.get('state')}"
            )
    return True, "all legacy commit statuses are successful"


def check_legacy_statuses(sha):
    combined = api_request("GET", f"/commits/{sha}/status")
    return legacy_statuses_are_green(combined)


def check_external_check_runs(sha):
    checks = api_get_pages(f"/commits/{sha}/check-runs", "check_runs")
    for check in checks:
        app = (check.get("app") or {}).get("slug", "")
        if app == "github-actions":
            continue
        if check.get("status") != "completed":
            return False, f"external check {check.get('name')} is not complete"
        if check.get("conclusion") not in ("success", "skipped"):
            return False, (
                f"external check {check.get('name')} concluded "
                f"{check.get('conclusion')}"
            )
    return True, "all external check runs are green"


def pr_changes_automerge_logic(pr_number):
    page = 1
    while True:
        files = api_request(
            "GET",
            f"/pulls/{pr_number}/files?per_page={PAGE_SIZE}&page={page}",
        )
        if not isinstance(files, list):
            raise ApiError(f"GitHub returned an invalid file list for PR #{pr_number}")
        for changed_file in files:
            paths = {
                changed_file.get("filename"),
                changed_file.get("previous_filename"),
            }
            if paths & AUTO_MERGE_TEST_PATHS:
                return True
        if len(files) < PAGE_SIZE:
            return False
        page += 1


def live_base_sha(base_ref):
    encoded_ref = urllib.parse.quote(base_ref, safe="")
    result = api_request("GET", f"/git/ref/heads/{encoded_ref}")
    return (result.get("object") or {}).get("sha")


def check_ci(pr):
    head = pr["head"]
    base = pr["base"]
    sha = head["sha"]
    branch = head["ref"]
    base_sha = base["sha"]
    current_base_sha = live_base_sha(base["ref"])
    if current_base_sha != base_sha:
        return False, (
            f"PR base is {base_sha}, but {base['ref']} is now "
            f"{current_base_sha}; update the PR branch and rerun CI"
        )

    required_events = ci_events_for_branch(branch)
    automerge_logic_changed = pr_changes_automerge_logic(pr["number"])

    event_runs = {}
    for event_name in required_events:
        runs = api_get_pages(
            "/actions/runs?head_sha="
            + urllib.parse.quote(sha, safe="")
            + "&event="
            + urllib.parse.quote(event_name, safe=""),
            "workflow_runs",
        )
        runs = matching_ci_runs(runs, sha, event_name, branch)
        event_runs[event_name] = latest_runs_by_workflow(runs)

    for event_name in required_events:
        selected = event_runs[event_name]
        if not any(run.get("name") == REQUIRED_WORKFLOW for run in selected):
            return False, f"waiting for {REQUIRED_WORKFLOW} ({event_name})"
        for run in selected:
            name = run.get("name", "<unnamed workflow>")
            if run.get("status") != "completed":
                return False, f"{name} ({event_name}) is {run.get('status')}"
            if run.get("conclusion") != "success":
                return False, (
                    f"{name} ({event_name}) concluded {run.get('conclusion')}"
                )

            association = pr_association(run, pr["number"])
            if event_name == "pull_request" and name == REQUIRED_WORKFLOW:
                if association is None:
                    return False, "PR workflow run is not associated with this PR"
            if association is not None:
                if association.get("head", {}).get("sha") != sha:
                    return False, f"{name} was associated with a different PR head"
                if association.get("base", {}).get("sha") != base_sha:
                    return False, (
                        f"{name} tested base {association.get('base', {}).get('sha')}, "
                        f"but current base is {base_sha}; update the PR branch and rerun CI"
                    )

            jobs = api_get_pages(
                f"/actions/runs/{run['id']}/jobs?filter=latest", "jobs"
            )
            required_jobs = ()
            if name == REQUIRED_WORKFLOW:
                required_jobs = ("xserver-build-ubuntu", "abi-changes-check")
                if event_name == "pull_request":
                    required_jobs += ("Check Signed-Off-By",)
                    if automerge_logic_changed:
                        required_jobs += ("Test CI-gated auto-merge",)
            green, reason = jobs_are_green(jobs, required_jobs)
            if not green:
                return False, f"{name} ({event_name}): {reason}"
            log(
                f"PASS: {name} ({event_name}), run {run['id']}, "
                f"{len(jobs)} jobs"
            )

    statuses_ok, status_reason = check_legacy_statuses(sha)
    if not statuses_ok:
        return False, status_reason
    external_ok, external_reason = check_external_check_runs(sha)
    if not external_ok:
        return False, external_reason
    return True, "all exact-head CI runs and external statuses are green"




def evaluate_pr(pr_number):
    log(f"Evaluating PR #{pr_number}")
    pr = api_request("GET", f"/pulls/{pr_number}")
    eligible, reason = current_pr_is_eligible(pr)
    if not eligible:
        log(f"WAIT: {reason}")
        return

    if not opt_in_is_active(pr_number):
        log("No active /ci-automerge opt-in from an authorized maintainer")
        return

    green, reason = check_ci(pr)
    if not green:
        log(f"WAIT: {reason}")
        return

    head_sha = pr["head"]["sha"]
    base_sha = pr["base"]["sha"]

    # Re-read both the authorization and PR refs immediately before merging.
    if not opt_in_is_active(pr_number):
        log("Opt-in was cancelled before merge")
        return
    fresh_pr = api_request("GET", f"/pulls/{pr_number}")
    eligible, reason = current_pr_is_eligible(fresh_pr)
    if not eligible:
        log(f"WAIT: PR changed before merge: {reason}")
        return
    if fresh_pr["head"]["sha"] != head_sha or fresh_pr["base"]["sha"] != base_sha:
        log("WAIT: PR head or base changed during the CI gate")
        return

    # Recheck the latest run state to avoid merging against an older green run.
    green, reason = check_ci(fresh_pr)
    if not green:
        log(f"WAIT: CI changed before merge: {reason}")
        return

    # Final authorization and ref check after the last (potentially lengthy) CI read.
    if not opt_in_is_active(pr_number):
        log("Opt-in was cancelled before merge")
        return
    final_pr = api_request("GET", f"/pulls/{pr_number}")
    eligible, reason = current_pr_is_eligible(final_pr)
    if not eligible:
        log(f"WAIT: PR changed immediately before merge: {reason}")
        return
    if final_pr["head"]["sha"] != head_sha or final_pr["base"]["sha"] != base_sha:
        log("WAIT: PR head or base changed immediately before merge")
        return
    if live_base_sha(final_pr["base"]["ref"]) != base_sha:
        log("WAIT: base branch moved immediately before merge")
        return

    result = api_request(
        "PUT",
        f"/pulls/{pr_number}/merge",
        {"sha": head_sha, "merge_method": "rebase"},
    )
    if result.get("merged"):
        log(f"MERGED: PR #{pr_number} at {head_sha}; merge commit {result.get('sha')}")
    else:
        raise ApiError(f"GitHub did not merge PR #{pr_number}: {result}")


def main():
    if not EVENT_PATH:
        raise ApiError("GITHUB_EVENT_PATH is unavailable")
    with open(EVENT_PATH, "r", encoding="utf-8") as event_file:
        event = json.load(event_file)

    command = None
    author = None
    if EVENT_NAME == "issue_comment":
        comment = event.get("comment", {})
        author = comment.get("user", {}).get("login", "")
        body = comment.get("body", "").strip()
        if body not in (OPT_IN_COMMAND, OPT_OUT_COMMAND):
            log("Ignoring issue comment that is not an auto-merge command")
            return
        if not user_has_merge_permission(author):
            log(f"Ignoring command from user without merge permission: {author!r}")
            return
        command = body

    numbers = get_event_pr_numbers(event)
    if not numbers:
        log("No eligible PR associated with this event")
        return
    for number in numbers:
        if command is not None:
            set_opt_in_state(number, command == OPT_IN_COMMAND, author)
        evaluate_pr(number)


if __name__ == "__main__":
    try:
        main()
    except (ApiError, KeyError, ValueError, OSError) as error:
        log(f"ERROR: {error}")
        sys.exit(1)
