#!/usr/bin/env python3
"""Checks the agent skills in skills/ against the engine they describe.

Without names it checks every skill, and that together they name everything the
engine offers: script classes, services, globals and value types, engine modules,
programs, guides and demos. With names it checks only those skills. `--run` also plays every
example headlessly and fails on a script error.

Usage: scripts/checks/skills-check.py [--run] [SKILL ...]
"""

import argparse
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKILLS = ROOT / "skills"
BINDINGS = ROOT / "mono.engine/script/bindings/api-dump.json"

# Past this an agent pays for more than it reads. Move detail to references/.
MOST_LINES = 200
MOST_DESCRIPTION = 500

# Programs at once. Each client starts its own GPU device and job system.
WORKERS = 3

SKILL_NAME = re.compile(r"`(atomic-[a-z-]+)`")
LINK = re.compile(r"\[[^\]]*\]\(([^)\s]+)\)")
# What a script prints or logs when it fails, on any host.
SCRIPT_ERROR = re.compile(r"\[(error|critical)\]|stack (begin|traceback)", re.IGNORECASE)


def frontmatter(text: str) -> dict[str, str]:
    """The `key: value` lines between the two fences a skill starts with."""
    match = re.match(r"---\n(.*?)\n---\n", text, re.DOTALL)
    if match is None:
        return {}
    pairs = (line.split(":", 1) for line in match[1].splitlines() if ":" in line)
    return {key.strip(): value.strip() for key, value in pairs}


def check_skill(folder: Path) -> list[str]:
    """What is wrong with one skill's own files."""
    entry = folder / "SKILL.md"
    if not entry.is_file():
        return [f"{folder.name}: no SKILL.md"]

    problems = []
    text = entry.read_text()
    fields = frontmatter(text)
    if fields.get("name") != folder.name:
        problems.append(f"{folder.name}: `name` is not the folder's name")
    if not 0 < len(fields.get("description", "")) <= MOST_DESCRIPTION:
        problems.append(f"{folder.name}: `description` is missing or over {MOST_DESCRIPTION} characters")

    pages = sorted(folder.rglob("*.md"))
    linked = set()
    for page in pages:
        body = page.read_text()
        where = page.relative_to(ROOT)
        lines = body.count("\n")
        if lines > MOST_LINES:
            problems.append(f"{where}: {lines} lines, over {MOST_LINES}")
        for name in sorted(set(SKILL_NAME.findall(body))):
            if not (SKILLS / name).is_dir():
                problems.append(f"{where}: there is no skill {name}")
        for target in LINK.findall(body):
            if "://" in target or target.startswith("#"):
                continue
            path = (page.parent / target.split("#")[0].replace("%20", " ")).resolve()
            linked.add(path)
            if not path.exists():
                problems.append(f"{where}: dead link {target}")
    for file in folder.rglob("*"):
        if file.is_file() and file != entry and file.resolve() not in linked:
            problems.append(f"{file.relative_to(ROOT)}: no page of the skill links to it")
    return problems


def offered() -> dict[str, list[str]]:
    """Everything the engine offers that some skill has to name, by kind."""
    dump = json.loads(BINDINGS.read_text())
    names = lambda key: [row["name"] for row in dump[key]]
    folders = lambda path: [entry.name for entry in sorted(path.iterdir()) if entry.is_dir()]
    return {
        "class": names("classes"),
        "service": names("services"),
        "global": names("globals"),
        "value type": [name for name in names("datatypes") if not name.endswith("Signal")],
        "guide": [page.name for page in sorted((ROOT / "docs/engine").glob("*.md"))],
        "module": [path.parent.name for path in sorted((ROOT / "mono.engine").glob("*/AGENTS.md"))],
        "program": [path.parent.name for path in sorted(ROOT.glob("mono.*/AGENTS.md"))],
        "demo": [name for name in folders(ROOT / "builtin_demos") if name != "shared"],
    }


def missing() -> list[str]:
    """What the engine offers and no skill names."""
    text = "\n".join(page.read_text() for page in SKILLS.rglob("*.md"))
    # Whole names, so `Weld` is not found inside `WeldConstraint`.
    words = lambda name: re.search(rf"(?<![\w-]){re.escape(name)}(?![\w-])", text)
    return [f"no skill names the {kind} {name}" for kind, names in offered().items() for name in names if not words(name)]


def check_types(build: Path, folder: Path) -> list[str]:
    """Type errors of one skill's Luau examples, from the engine's own checker."""
    if not any(folder.rglob("*.luau")):
        return []
    program = build / "tools/scriptcheck"
    if not program.exists():
        return [f"{program} is not built: run `just build scriptcheck`"]
    result = subprocess.run([program, folder], capture_output=True, text=True, cwd=ROOT)
    return (result.stdout + result.stderr).strip().splitlines() if result.returncode != 0 else []


def run_example(build: Path, example: Path) -> list[str]:
    """Plays one example for two seconds with no window.

    The client plays both sides of a game. A name that ends in `.server.luau` is
    for what only the server program has. `X.client.luau` is played with `X.luau`.
    """
    server = example.name.endswith(".server.luau")
    if ".client." in example.name and example.with_name(example.name.replace(".client.", ".")).exists():
        return []
    program = build / ("server/server" if server else "client/client")
    if not program.exists():
        return [f"{program} is not built"]
    if server:
        arguments = ["--game", example, "--ticks", "60"]
    else:
        arguments = ["--script", example, "--headless", "--frames", "120", "--max-fps", "60"]

    where = example.relative_to(ROOT)
    try:
        result = subprocess.run([program, *arguments], capture_output=True, text=True, cwd=ROOT, timeout=180)
    except subprocess.TimeoutExpired:
        return [f"{where}: still running after 180 s"]
    lines = [line for line in (result.stdout + result.stderr).splitlines() if SCRIPT_ERROR.search(line)]
    if result.returncode != 0:
        lines.append(f"exit code {result.returncode}")
    return [f"{where}: {line}" for line in lines[:8]]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("skills", nargs="*", help="check only these skills")
    parser.add_argument("--build", type=Path, default=ROOT / ".cache/build/dev", help="build tree with the tools")
    parser.add_argument("--run", action="store_true", help="play every example headlessly")
    options = parser.parse_args()
    os.nice(10)  # the examples must not slow down whoever uses the machine

    folders = [SKILLS / name for name in options.skills] or [path for path in sorted(SKILLS.iterdir()) if path.is_dir()]
    problems = [problem for folder in folders for problem in check_skill(folder)]
    if not options.skills:
        problems += missing()
    with ThreadPoolExecutor(WORKERS) as pool:
        jobs = [pool.submit(check_types, options.build, folder) for folder in folders]
        if options.run:
            examples = [
                example
                for folder in folders
                for example in sorted((folder / "examples").glob("*"))
                if example.suffix in (".luau", ".js")
            ]
            jobs += [pool.submit(run_example, options.build, example) for example in examples]
        problems += [problem for job in jobs for problem in job.result()]

    print("\n".join(problems) or f"skills ok - {len(folders)} checked")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
