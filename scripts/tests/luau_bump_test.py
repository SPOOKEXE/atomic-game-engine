#!/usr/bin/env python3
"""Run luau-bump against local repositories standing in for Luau and luau-lsp."""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "toolchain" / "luau-bump.sh"
LSP = "mono.vendor/luau-lsp"
LUAU = "mono.vendor/luau"
NOTICES = "docs/THIRD_PARTY_NOTICES.md"


class LuauBumpTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="luau-bump-test-")
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        self.luau, self.lsp, self.root = base / "luau", base / "luau-lsp", base / "root"
        self.env = {
            **{key: value for key, value in os.environ.items() if not key.startswith("GIT_")},
            "GIT_CONFIG_GLOBAL": os.devnull,
            "GIT_ALLOW_PROTOCOL": "file",
            "GIT_AUTHOR_NAME": "Fixture",
            "GIT_AUTHOR_EMAIL": "fixture@example.invalid",
            "GIT_COMMITTER_NAME": "Fixture",
            "GIT_COMMITTER_EMAIL": "fixture@example.invalid",
        }
        for repo in (self.luau, self.lsp, self.root):
            repo.mkdir()
            self.git(repo, "init", "--initial-branch=main")

        self.commit(self.luau, "0.1", day=1)
        self.git(self.lsp, "submodule", "add", self.luau.as_uri(), "luau")
        self.commit(self.lsp, "1.9.0", day=1)

        self.git(self.root, "submodule", "add", self.lsp.as_uri(), LSP)
        self.git(self.root, "submodule", "add", self.luau.as_uri(), LUAU)
        self.git(self.root, "submodule", "update", "--init", "--recursive")
        (self.root / "docs").mkdir()
        self.notices = (
            "| [Luau](https://x/luau) | `0.1` | MIT `kept` |\n"
            "| [luau-lsp](https://x/luau-lsp) | `1.9.0` | MIT |\n"
        )
        (self.root / NOTICES).write_text(self.notices)
        self.commit(self.root, "fixture", day=1)
        self.before = self.pins()

        # 1.10.0 sorts before 1.9.0 as text. `main` then moves past the release.
        self.release = self.move_upstream("1.10.0", "0.2", day=2)
        self.unreleased = self.move_upstream(None, "0.3", day=3)

    def git(self, repo: Path, *args: str, **env: str) -> str:
        command = ["git", "-C", str(repo), *args]
        result = subprocess.run(command, env={**self.env, **env}, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.strip()

    def commit(self, repo: Path, tag: str | None, *, day: int) -> str:
        date = f"2026-01-{day:02}T00:00:00Z"
        self.git(repo, "add", "--all")
        self.git(repo, "commit", "--allow-empty", "-m", "fixture", GIT_COMMITTER_DATE=date)
        if tag:
            # Annotated, so the tag object and the commit have different names.
            self.git(repo, "tag", "-a", "-m", tag, tag)
        return self.git(repo, "rev-parse", "HEAD")

    def move_upstream(self, lsp_tag: str | None, luau_tag: str, *, day: int) -> tuple[str, str]:
        luau = self.commit(self.luau, luau_tag, day=day)
        self.git(self.lsp / "luau", "fetch", "origin")
        self.git(self.lsp / "luau", "checkout", "--detach", luau)
        return self.commit(self.lsp, lsp_tag, day=day), luau

    def pins(self) -> tuple[str, str]:
        return self.git(self.root, "rev-parse", f":{LSP}"), self.git(self.root, "rev-parse", f":{LUAU}")

    def bump(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            ["bash", str(SCRIPT), *args], cwd=self.root, env=self.env, text=True, capture_output=True
        )

    def test_moves_both_pins_and_never_back(self):
        status = self.bump("--check")
        self.assertEqual(status.returncode, 0, status.stderr)
        self.assertIn("1.9.0 -> 1.10.0", status.stdout)
        self.assertIn("0.1 -> 0.2", status.stdout)
        self.assertEqual(self.pins(), self.before)

        moved = self.bump()
        self.assertEqual(moved.returncode, 0, moved.stderr)
        self.assertEqual(self.pins(), self.release)
        for path, want in ((LSP, self.release[0]), (f"{LSP}/luau", self.release[1]), (LUAU, self.release[1])):
            self.assertEqual(self.git(self.root / path, "rev-parse", "HEAD"), want, path)
        self.assertEqual(
            (self.root / NOTICES).read_text(),
            "| [Luau](https://x/luau) | `0.2` | MIT `kept` |\n"
            "| [luau-lsp](https://x/luau-lsp) | `1.10.0` | MIT |\n",
        )

        self.assertIn("already pinned", self.bump().stdout)
        # What a bump cut off after it staged the pins leaves behind.
        written = (self.root / NOTICES).read_text()
        (self.root / NOTICES).write_text(self.notices)
        self.git(self.root / LUAU, "checkout", self.before[1])
        self.assertEqual(self.bump().returncode, 0)
        self.assertEqual(self.git(self.root / LUAU, "rev-parse", "HEAD"), self.release[1])
        self.assertEqual((self.root / NOTICES).read_text(), written)

        self.assertEqual(self.bump("main").returncode, 0)
        self.assertEqual(self.pins(), self.unreleased)
        self.assertIn("newer than release 1.10.0", self.bump().stdout)
        self.assertEqual(self.pins(), self.unreleased)
        # Pins that disagree are repaired rather than kept as newer.
        self.git(self.root, "update-index", "--cacheinfo", f"160000,{self.before[1]},{LUAU}")
        self.assertEqual(self.bump().returncode, 0)
        self.assertEqual(self.pins(), self.release)

        # The command a bump prints to undo itself.
        self.assertIn(f"luau-bump.sh {self.before[0]}", moved.stdout)
        self.assertEqual(self.bump(self.before[0]).returncode, 0)
        self.assertEqual(self.pins(), self.before)
        self.assertEqual((self.root / NOTICES).read_text(), self.notices)

    def test_refusal_leaves_the_pins_alone(self):
        unknown = self.bump("no-such-ref")
        self.assertNotEqual(unknown.returncode, 0)
        self.assertIn("no 'no-such-ref'", unknown.stderr)

        nested = self.root / LSP / "luau/file.txt"
        nested.write_text("hand edit\n")
        self.git(nested.parent, "add", "file.txt")
        dirty = self.bump()
        self.assertNotEqual(dirty.returncode, 0)
        self.assertIn(f"{LSP}/luau has local edits", dirty.stderr)
        self.assertEqual(self.pins(), self.before)


if __name__ == "__main__":
    unittest.main()
