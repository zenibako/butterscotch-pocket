import os
import unittest
from unittest import mock

import merge_decision as md

HEAD = "a" * 40
REPO = {"full_name": "zenibako/butterscotch-pocket"}


def pr(**over):
    base = {"user": {"login": "zenibako"}, "draft": False,
            "head": {"sha": HEAD, "repo": REPO}, "base": {"repo": REPO},
            "labels": [{"name": "Review effort 2/5"}]}
    base.update(over)
    return base


def review(sha=HEAD, security=md.SECURITY_OK):
    body = ("## PR Reviewer Guide\n<!-- pr-agent:review:full -->\n"
            f"(Review updated until commit https://github.com/zenibako/butterscotch-pocket/commit/{sha})\n"
            f"{security}")
    return [{"user": {"login": md.PR_AGENT}, "body": body}]


FILES = [{"filename": "src/vm/thing.c"}]


class Decide(unittest.TestCase):
    def test_small_clean_pr_merges(self):
        verdict, _ = md.decide(pr(), FILES, review(), [])
        self.assertEqual(verdict, "merge")

    def test_other_authors_need_owner(self):
        verdict, _ = md.decide(pr(user={"login": "someone"}), FILES, review(), [])
        self.assertEqual(verdict, "owner")

    def test_fork_branch_needs_owner(self):
        head = {"sha": HEAD, "repo": {"full_name": "someone/butterscotch-pocket"}}
        self.assertEqual(md.decide(pr(head=head), FILES, review(), [])[0], "owner")
        self.assertEqual(md.decide(pr(head={"sha": HEAD, "repo": None}), FILES, review(), [])[0], "owner")

    def test_draft_needs_owner(self):
        self.assertEqual(md.decide(pr(draft=True), FILES, review(), [])[0], "owner")

    def test_waits_for_pr_agent(self):
        self.assertEqual(md.decide(pr(), FILES, [], [])[0], "wait")
        self.assertEqual(md.decide(pr(), FILES, review(sha="b" * 40), [])[0], "wait")
        self.assertEqual(md.decide(pr(labels=[]), FILES, review(), [])[0], "wait")
        unnamed = [{"user": {"login": md.PR_AGENT}, "body": "<!-- pr-agent:review:full -->\n" + md.SECURITY_OK}]
        self.assertEqual(md.decide(pr(), FILES, unnamed, [])[0], "wait")

    def test_large_effort_needs_owner(self):
        verdict, reasons = md.decide(pr(labels=[{"name": "Review effort 3/5"}]), FILES, review(), [])
        self.assertEqual(verdict, "owner")
        self.assertIn("effort 3/5", reasons[0])

    def test_security_concern_needs_owner(self):
        verdict, _ = md.decide(pr(), FILES, review(security="Security concerns: token"), [])
        self.assertEqual(verdict, "owner")

    def test_coderabbit_changes_requested_needs_owner(self):
        reviews = [{"user": {"login": md.CODERABBIT}, "state": "CHANGES_REQUESTED"},
                   {"user": {"login": md.CODERABBIT}, "state": "COMMENTED"}]
        self.assertEqual(md.decide(pr(), FILES, review(), reviews)[0], "owner")
        reviews.append({"user": {"login": md.CODERABBIT}, "state": "APPROVED"})
        self.assertEqual(md.decide(pr(), FILES, review(), reviews)[0], "merge")

    def test_calling_repository_adds_review_paths(self):
        self.assertFalse(md.review_path("gradle.properties"))
        with mock.patch.dict(os.environ, {"EXTRA_REVIEW_PATHS": "gradle.properties\n  release/*\n\n"}):
            self.assertTrue(md.review_path("gradle.properties"))
            self.assertTrue(md.review_path("release/notes.txt"))
            self.assertTrue(md.review_path(".github/workflows/build.yml"))
            self.assertFalse(md.review_path("src/main.c"))

    def test_review_paths_need_owner(self):
        for name in (".github/workflows/build.yml", "scripts/ci/selection.py", "vcpkg.json"):
            with self.subTest(name=name):
                files = [{"filename": name}]
                self.assertEqual(md.decide(pr(), files, review(), [])[0], "owner")
        moved = [{"filename": "docs/x.yml", "previous_filename": ".github/x.yml"}]
        self.assertEqual(md.decide(pr(), moved, review(), [])[0], "owner")

    def test_reads_reviewed_head_from_state_block(self):
        def state(sha):
            body = ('<!-- pr-agent:review:full -->\n' + md.SECURITY_OK +
                    '\n<!-- pr-agent-review-state:v1\n&#123;"findings":[],"last_run":&#123;'
                    f'"complete":true,"head_sha":"{sha}","kind":"full"&#125;&#125;\n-->')
            return [{"user": {"login": md.PR_AGENT}, "body": body}]
        self.assertEqual(md.decide(pr(), FILES, state(HEAD), [])[0], "merge")
        self.assertEqual(md.decide(pr(), FILES, state("c" * 40), [])[0], "wait")

    def test_newest_pr_agent_review_wins(self):
        comments = review(security="Security concerns: x") + review()
        self.assertEqual(md.decide(pr(), FILES, comments, [])[0], "merge")


class Apply(unittest.TestCase):
    class FakeGitHub:
        def __init__(self, enabled_by, enabled_at="2026-12-23T10:00:00Z"):
            self.state = None if enabled_by is None else {
                "enabledBy": {"login": enabled_by}, "enabledAt": enabled_at}
            self.calls = []

        def graphql(self, query, **_):
            self.calls.append(query.split("(")[0].split()[-1])
            return {"node": {"autoMergeRequest": self.state}}

    PR = {"node_id": "PR_1", "head": {"sha": HEAD}}
    PUSHED_AT = "2026-12-23T11:00:00Z"

    def apply_with(self, verdict, enabled_by):
        gh = self.FakeGitHub(enabled_by)
        return md.apply(gh, self.PR, verdict), gh.calls

    def test_turns_on_for_merge(self):
        self.assertEqual(self.apply_with("merge", None)[0], "auto-merge turned on")

    def test_turns_its_own_off_for_owner_and_wait(self):
        for verdict in ("owner", "wait"):
            for login in sorted(md.ACTIONS_BOT):
                with self.subTest(verdict=verdict, login=login):
                    self.assertEqual(self.apply_with(verdict, login)[0], "auto-merge turned off")

    def test_reset_turns_off_anyones_earlier_auto_merge(self):
        for login in ("zenibako", "github-actions"):
            with self.subTest(login=login):
                gh = self.FakeGitHub(login)
                self.assertIn(login, md.reset(gh, self.PR, HEAD, self.PUSHED_AT))
                self.assertEqual(gh.calls, ["query", "mutation"])

    def test_reset_keeps_auto_merge_turned_on_after_the_push(self):
        gh = self.FakeGitHub("zenibako", enabled_at="2026-12-23T12:00:00Z")
        self.assertIsNone(md.reset(gh, self.PR, HEAD, self.PUSHED_AT))
        self.assertEqual(gh.calls, ["query"])

    def test_reset_for_an_older_push_does_nothing(self):
        gh = self.FakeGitHub("zenibako")
        self.assertIsNone(md.reset(gh, self.PR, "d" * 40, self.PUSHED_AT))
        self.assertEqual(gh.calls, [])

    def test_reset_without_auto_merge_does_nothing(self):
        gh = self.FakeGitHub(None)
        self.assertIsNone(md.reset(gh, self.PR, HEAD, self.PUSHED_AT))
        self.assertEqual(gh.calls, ["query"])

    def test_leaves_the_owners_auto_merge_alone(self):
        for verdict in ("owner", "wait"):
            with self.subTest(verdict=verdict):
                self.assertIsNone(self.apply_with(verdict, "zenibako")[0])


if __name__ == "__main__":
    unittest.main()
