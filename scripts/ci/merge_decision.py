#!/usr/bin/env python3
"""Merge decision for zenibako's own PRs. Uses only Python's stdlib.

Reads the PR-Agent effort label and review, CodeRabbit's latest review state
and the changed paths, and records the verdict as a "merge-decision" check run
on the PR head. In shadow mode (the default) it only reports. In merge mode it
turns on native auto-merge for a small PR, so the ruleset (green "CI result",
resolved threads) decides when it actually lands, and turns its own auto-merge
off again when a later push makes the PR need the owner.
"""
import fnmatch
import json
import os
import re
import sys
import urllib.error
import urllib.request

API = os.environ.get("GITHUB_API_URL", "https://api.github.com")
CHECK_NAME = "merge-decision"
AUTHORS = frozenset({"zenibako", "claude[bot]"})
PR_AGENT = "zenibako-pr-agent[bot]"
CODERABBIT = "coderabbitai[bot]"
MAX_EFFORT = 2
# Changes here always need the owner, whatever their size.
REVIEW_PATHS = (
    ".github/*", "scripts/ci/*", "CODEOWNERS", ".gitmodules", "src/openfpga/release/*",
    "*.lock", "vcpkg.json", "vcpkg-configuration.json",
)
EFFORT_LABEL = re.compile(r"^Review effort (\d)/5$")
# PR-Agent's review names the commit it covers in its state block, and in
# "Review updated until commit ..." once it has updated the review.
REVIEWED_HEAD = (
    re.compile(r'"last_run":\s*(?:\{|&#123;)[^}]*?"head_sha":\s*"([0-9a-f]{40})"'),
    re.compile(r"Review updated until commit https://github\.com/[^/]+/[^/]+/commit/([0-9a-f]{40})"),
)
SECURITY_OK = "No security concerns identified"


def review_patterns():
    """REVIEW_PATHS plus the calling repository's own, one per line."""
    extra = os.environ.get("EXTRA_REVIEW_PATHS", "").splitlines()
    return REVIEW_PATHS + tuple(p.strip() for p in extra if p.strip())


def review_path(path):
    return any(fnmatch.fnmatch(path, pattern) for pattern in review_patterns())


def pr_agent_review(comments):
    """The newest persistent PR-Agent review comment body, or None."""
    bodies = [c["body"] for c in comments
              if c["user"]["login"] == PR_AGENT and "pr-agent:review" in c["body"]]
    return bodies[-1] if bodies else None


def decide(pr, files, comments, reviews):
    """Return (verdict, reasons). verdict: merge | owner | wait."""
    head = pr["head"]["sha"]
    if pr["user"]["login"] not in AUTHORS:
        return "owner", [f"opened by {pr['user']['login']}, not by zenibako or Claude"]
    if pr["head"]["repo"] is None or pr["head"]["repo"]["full_name"] != pr["base"]["repo"]["full_name"]:
        return "owner", ["the branch is in another repository"]
    if pr["draft"]:
        return "owner", ["the PR is a draft"]

    review = pr_agent_review(comments)
    if review is None:
        return "wait", ["waiting for PR-Agent's review"]
    reviewed = next((m.group(1) for m in (p.search(review) for p in REVIEWED_HEAD) if m), None)
    # A review that names no commit can't be shown to cover this head.
    if reviewed != head:
        return "wait", ["waiting for PR-Agent to review the latest commit"]

    reasons = []
    efforts = [int(m.group(1)) for m in (EFFORT_LABEL.match(l["name"]) for l in pr["labels"]) if m]
    if not efforts:
        return "wait", ["waiting for PR-Agent's effort label"]
    if max(efforts) > MAX_EFFORT:
        reasons.append(f"review effort {max(efforts)}/5 is above {MAX_EFFORT}")
    if SECURITY_OK not in review:
        reasons.append("PR-Agent flagged a security concern")

    latest = {}
    for r in reviews:
        if r["state"] != "COMMENTED":
            latest[r["user"]["login"]] = r["state"]
    if latest.get(CODERABBIT) == "CHANGES_REQUESTED":
        reasons.append("CodeRabbit requested changes")

    flagged = sorted({f["filename"] for f in files if review_path(f["filename"])}
                     | {f["previous_filename"] for f in files
                        if f.get("previous_filename") and review_path(f["previous_filename"])})
    if flagged:
        shown = ", ".join(flagged[:5]) + (" and more" if len(flagged) > 5 else "")
        reasons.append(f"touches review paths: {shown}")

    if reasons:
        return "owner", reasons
    return "merge", [f"review effort {max(efforts)}/5, no security concern, no review paths"]


class GitHub:
    def __init__(self, repo, token):
        self.repo, self.token = repo, token

    def call(self, method, path, body=None):
        url = path if path.startswith("http") else f"{API}{path}"
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(url, data=data, method=method, headers={
            "Authorization": f"Bearer {self.token}",
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28",
        })
        with urllib.request.urlopen(req, timeout=30) as resp:
            return json.loads(resp.read() or b"null")

    def pages(self, path):
        out, page = [], 1
        while True:
            sep = "&" if "?" in path else "?"
            batch = self.call("GET", f"/repos/{self.repo}{path}{sep}per_page=100&page={page}")
            out.extend(batch)
            if len(batch) < 100:
                return out
            page += 1

    def graphql(self, query, **variables):
        result = self.call("POST", f"{API}/graphql", {"query": query, "variables": variables})
        if result.get("errors"):
            raise RuntimeError(result["errors"][0].get("message", "GraphQL error"))
        return result["data"]


# GraphQL names the Actions bot "github-actions", REST "github-actions[bot]".
ACTIONS_BOT = frozenset({"github-actions", "github-actions[bot]"})
TITLES = {"merge": "Would auto-merge", "owner": "Needs you", "wait": "Waiting for bot review"}
AUTO_MERGE = """query($id: ID!) { node(id: $id) { ... on PullRequest {
  autoMergeRequest { enabledAt enabledBy { login } } } } }"""
ENABLE = """mutation($id: ID!) { enablePullRequestAutoMerge(input: {pullRequestId: $id}) {
  clientMutationId } }"""
DISABLE = """mutation($id: ID!) { disablePullRequestAutoMerge(input: {pullRequestId: $id}) {
  clientMutationId } }"""


def apply(gh, pr, verdict):
    """Merge mode only: own auto-merge on for merge, off otherwise.

    "wait" turns it off too: after a push the old verdict no longer holds,
    and green CI must not land the PR before PR-Agent reviews the new head.
    """
    state = gh.graphql(AUTO_MERGE, id=pr["node_id"])["node"]["autoMergeRequest"]
    ours = state is not None and state["enabledBy"]["login"] in ACTIONS_BOT
    if verdict == "merge" and state is None:
        gh.graphql(ENABLE, id=pr["node_id"])
        return "auto-merge turned on"
    if verdict != "merge" and ours:
        gh.graphql(DISABLE, id=pr["node_id"])
        return "auto-merge turned off"
    return None


def reset(gh, pr, pushed_sha, pushed_at):
    """After a push, turn off auto-merge that was turned on before it.

    GitHub keeps auto-merge on when someone with write access pushes, so a
    one-click merge of the commit someone saw would also land a later commit
    nobody has looked at. This matches the GitLab flow, where a push cancels
    the approval. Auto-merge turned on after the push (by the owner, or by
    the decider for the new head) is left alone, so a late reset can't undo
    a newer decision, and a reset for an older push leaves it to the newer
    push's own reset.
    """
    if pr["head"]["sha"] != pushed_sha:
        return None
    state = gh.graphql(AUTO_MERGE, id=pr["node_id"])["node"]["autoMergeRequest"]
    if state is None or state["enabledAt"] > pushed_at:
        return None
    gh.graphql(DISABLE, id=pr["node_id"])
    return f"auto-merge turned off after a push (it was on by {state['enabledBy']['login']})"


def main():
    repo, number = os.environ["GITHUB_REPOSITORY"], int(os.environ["PR_NUMBER"])
    mode = os.environ.get("MERGE_DECISION_MODE", "shadow").strip() or "shadow"
    gh = GitHub(repo, os.environ["GITHUB_TOKEN"])
    pr = gh.call("GET", f"/repos/{repo}/pulls/{number}")
    if pr["state"] != "open":
        print(f"#{number} is {pr['state']}; nothing to decide")
        return 0
    if "--reset-auto-merge" in sys.argv[1:]:
        result = reset(gh, pr, os.environ["PUSHED_SHA"], os.environ["PUSHED_AT"])
        print(f"#{number}: {result or 'nothing to turn off'}")
        return 0
    verdict, reasons = decide(pr, gh.pages(f"/pulls/{number}/files"),
                              gh.pages(f"/issues/{number}/comments"),
                              gh.pages(f"/pulls/{number}/reviews"))
    action = apply(gh, pr, verdict) if mode == "merge" else None
    lines = [f"- {r}" for r in reasons]
    lines.append(f"\nMode: {mode}." + (f" {action[0].upper()}{action[1:]}." if action else
                 " Reporting only, nothing changed." if mode != "merge" else ""))
    gh.call("POST", f"/repos/{repo}/check-runs", {
        "name": CHECK_NAME, "head_sha": pr["head"]["sha"], "status": "completed",
        "conclusion": "success" if verdict == "merge" and mode == "merge" else "neutral",
        "output": {"title": TITLES[verdict], "summary": "\n".join(lines)},
    })
    print(f"#{number} {verdict} ({mode}): {'; '.join(reasons)}" + (f"; {action}" if action else ""))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except urllib.error.HTTPError as err:
        print(f"GitHub API {err.code} on {err.url}", file=sys.stderr)
        sys.exit(1)
