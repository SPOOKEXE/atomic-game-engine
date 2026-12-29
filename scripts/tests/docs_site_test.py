#!/usr/bin/env python3
"""What `scripts/docs-site` finds wrong and what it dates, on a small made-up engine."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "docs-site"))

from api import DUMP, PROPERTIES, Api  # noqa: E402
from history import NEXT  # noqa: E402


def method(name: str, kind: str = "method", **data) -> dict:
    return {"kind": kind, "name": name, "parameters": [], "returns": "()", **data}


def dump(*, members: list, enums: list, shared: list) -> dict:
    return {
        "classes": [
            {"name": "Instance", "superclass": None, "tags": ["NotCreatable"], "members": shared},
            {"name": "Lamp", "superclass": "Instance", "tags": [], "members": members},
        ],
        "datatypes": [
            {"name": "Vector3", "members": [], "constructors": [{"name": "new", "returns": "Vector3"}, {"name": "new", "returns": "Vector3"}]},
            {"name": "LampSignal", "tags": ["Signal"], "members": [method("Connect")]},
        ],
        "enums": enums,
        "services": [],
        "globals": [{"name": "warn", "kind": "function", "parameters": [], "returns": "()"}],
        "types": [{"name": "LampOptions", "fields": [{"name": "Glow", "type": "number"}]}],
    }


BRIGHT = {"kind": "property", "name": "Bright", "type": "number", "writable": True}
GOOD = """
title = "Lamps"
[globals]
warn = "Writes a warning."
[types]
LampOptions = "Options."
[classes.Instance]
summary = "The root."
[classes.Lamp]
summary = "Gives light."
members.Blink = "Goes off and on."
[datatypes.Vector3]
summary = "Three numbers."
members.new = ["From nothing.", "From three numbers."]
[enums.Glass]
summary = "What it is made of."
"""


class DocsSite(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, data: dict, text: str, properties: dict) -> None:
        files = {DUMP: json.dumps(data), PROPERTIES: json.dumps({"classes": {"Lamp": {"properties": properties}}}), "docs/api/lamps.toml": text}
        for file, body in files.items():
            (self.root / file).parent.mkdir(parents=True, exist_ok=True)
            (self.root / file).write_text(body)

    def git(self, *words: str) -> None:
        subprocess.run(
            ["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "-c", "tag.gpgsign=false", "-C", str(self.root), *words],
            check=True, capture_output=True,
        )

    def test_a_release_dates_names_and_every_gap_is_told(self):
        glass = {"name": "Glass", "items": [{"name": "Clear", "value": 0}]}
        self.git("init", "-q")
        # Three states: Blink and Glass come in v0.2.0, Bright after it, and Old goes.
        self.write(dump(members=[method("Old")], enums=[], shared=[]), "", {})
        self.git("add", ".")
        self.git("commit", "-qm", "one")
        self.git("tag", "v0.1.0")
        self.write(dump(members=[], enums=[glass], shared=[method("Blink")]), "", {})
        self.git("add", ".")
        self.git("commit", "-qm", "two")
        self.git("tag", "v0.2.0")
        self.git("branch", "v0.2.0")
        now = dump(members=[BRIGHT], enums=[glass], shared=[method("Blink")])
        self.write(now, GOOD, {"Bright": {"description": "Read-only: how much light.", "default": "1"}})

        api = Api(self.root)
        self.assertEqual(api.problems, [])
        lamp = api.entries["class", "Lamp"]
        members = {member.name: member for member in lamp.members}
        self.assertEqual((lamp.since, members["Bright"].since, members["Blink"].since), ("", NEXT, "v0.2.0"))
        self.assertEqual((members["Bright"].text, members["Blink"].declared), ("How much light.", "Instance"))
        self.assertEqual(api.entries["enum", "Glass"].since, "v0.2.0")
        self.assertEqual([release for release, _, _ in api.history.releases], [NEXT, "v0.2.0"])
        self.assertIn(("class", "Lamp", "Old"), api.history.releases[1][2])
        self.assertEqual([member.text for member in api.entries["datatype", "Vector3"].members], ["From nothing.", "From three numbers."])
        self.assertEqual([signal["name"] for signal in api.signals], ["LampSignal"])

        # Each wrong line of the text is one problem that names its place.
        wrong = {
            'members.Blink = "Goes off and on."': "Instance.Blink (method): no class",
            'warn = "Writes a warning."': "warn: no text",
            'LampOptions = "Options."': "LampOptions: no text",
            'summary = "Gives light."': "class Lamp: no summary",
            '[enums.Glass]\nsummary = "What it is made of."': "enum Glass: no file",
        }
        for line, problem in wrong.items():
            with self.subTest(problem):
                self.write(now, GOOD.replace(line, ""), {"Bright": {"description": "Light."}})
                self.assertTrue(any(problem in each for each in Api(self.root).problems), Api(self.root).problems)
        extra = {
            '[classes.Lamp.members]\nBright = "Again."': "is its C++ ecs::PropertyDoc",
            '[classes.Lamp.members]\nGone = "Not there."': "no member named Gone",
            '[classes.Chair]\nsummary = "Sit."': "has no such class",
            '[enums.Lamp]\nsumary = "Typo."': "has no such enum",
        }
        base = GOOD.replace('members.Blink = "Goes off and on."\n', "")
        for more, problem in extra.items():
            with self.subTest(problem):
                self.write(now, base + more, {"Bright": {"description": "Light."}})
                self.assertTrue(any(problem in each for each in Api(self.root).problems), Api(self.root).problems)
        self.write(now, GOOD.replace('["From nothing.", "From three numbers."]', '["One text for two."]'), {"Bright": {"description": "Light."}})
        self.assertTrue(any("a list of 2" in each for each in Api(self.root).problems))

    def test_a_clone_without_tags_has_no_history(self):
        self.write(dump(members=[BRIGHT], enums=[{"name": "Glass", "items": []}], shared=[method("Blink")]), GOOD, {"Bright": {"description": "Light."}})
        api = Api(self.root)
        self.assertEqual((api.problems, api.history.releases, api.history.oldest), ([], [], ""))


if __name__ == "__main__":
    unittest.main()
