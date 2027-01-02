"""Which release each name of the script API came with, read from the release tags.

Every release has its `api-dump.json` in git, so nobody keeps a list of what is new.
A clone without tags has no history: then no page says "new", and nothing fails.
"""

import json
import re
import subprocess
from pathlib import Path

# (kind of page, its name, a member or item of it or ""). The dump's own spelling.
Name = tuple[str, str, str]
NEXT = "next release"


def names_of(dump: dict) -> set[Name]:
    """Every name one dump has."""
    found: set[Name] = set()
    services = {row["type"]: row["name"] for row in dump["services"]}
    for kind, table in (("class", dump["classes"]), ("datatype", dump["datatypes"])):
        for row in table:
            # Signals share one page, whatever each is called.
            if "Signal" in row.get("tags", []) and row["name"] not in services:
                continue
            shown = "class" if row["name"] in services else kind
            name = services.get(row["name"], row["name"])
            found.add((shown, name, ""))
            for key in ("members", "constructors", "constants"):
                found |= {(shown, name, member["name"]) for member in row.get(key, [])}
    for row in dump["enums"]:
        found.add(("enum", row["name"], ""))
        found |= {("enum", row["name"], item["name"]) for item in row["items"]}
    for row in dump["globals"]:
        if row["kind"] == "library" and "datatype" not in row:
            found.add(("library", row["name"], ""))
            found |= {("library", row["name"], each["name"]) for key in ("functions", "values") for each in row[key]}
    return found


class History:
    """The first release of each name, and what each release added and removed."""

    def __init__(self, root: Path, path: str):
        def git(*words: str) -> str:
            run = subprocess.run(["git", "-C", str(root), *words], capture_output=True, text=True, check=False)
            return run.stdout if run.returncode == 0 else ""

        tags = [tag for tag in git("tag", "--list", "v*", "--sort=v:refname").split() if re.fullmatch(r"v\d+\.\d+\.\d+", tag)]
        states: list[tuple[str, set[Name]]] = []
        for tag in tags:
            # A branch can have the tag's name.
            text = git("show", f"refs/tags/{tag}:{path}")
            if text:
                states.append((tag, names_of(json.loads(text))))
        if states:
            states.append((NEXT, names_of(json.loads((root / path).read_text()))))

        # The oldest dump has names of many releases, so it says nothing of when.
        self.oldest = states[0][0] if states else ""
        self.first: dict[Name, str] = {}
        # Newest first: (release, added, removed).
        self.releases: list[tuple[str, set[Name], set[Name]]] = []
        for (_, before), (release, after) in zip(states, states[1:]):
            added, removed = after - before, before - after
            for name in added:
                self.first[name] = release
            for name in removed:
                self.first.pop(name, None)
            if added or removed:
                self.releases.insert(0, (release, added, removed))

    def since(self, kind: str, name: str, member: str = "") -> str:
        """The release a name is new in, or "" for one the oldest dump has."""
        return self.first.get((kind, name, member), "")
