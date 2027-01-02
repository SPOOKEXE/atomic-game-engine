#!/usr/bin/env python3
"""Write docs/engine/HOOKS.md from docs/hooks.toml, and hold both to the code.

Usage:
    hooks-doc.py                       write the page
    hooks-doc.py --check               fail if the page is stale, if the toml and
                                       the hooks registered in code disagree, or
                                       if a shipped preset compiles test hooks in
    hooks-doc.py --check --staged F... the same, only when one of the files is
                                       where a hook is registered or listed
    hooks-doc.py --absent-from F...    fail if a program contains a test hook name

Where each family's names live in code is `sites` on its [[family]] entry: every
string literal there that starts with one of the family's prefixes is a
registered hook. Two families are read differently. Data capture names are
composed from the channel list in DataCapture.cpp, and a test hook is any
`ENGINE_TEST_HOOK(variable, "name")` under the source trees.
"""

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = "docs/hooks.toml"
PAGE = "docs/engine/HOOKS.md"
FAMILIES_HPP = "mono.engine/core/include/engine/core/Hooks.hpp"
CHANNELS_CPP = "mono.engine/render/src/capture/DataCapture.cpp"
BIND_CPP = "mono.engine/render/src/capture/DataFactoryHookBind.cpp"
PRESETS = "CMakePresets.json"

# What package-release.sh and the cross build ship, and what has to arm hooks.
SHIPPED_PRESETS = ("release", "dist-dev", "windows-cross")
TEST_PRESETS = ("dev", "ci", "bench", "release-tests")

TEST_HOOK = re.compile(r'ENGINE_TEST_HOOK\(\s*\w+\s*,\s*"([^"]*)"\s*\)')
HOOK_NAME = re.compile(r"[a-z][a-z0-9_-]*(\.[a-z0-9_-]+)+")


def code_channels(root):
    """Return (all channel names in enum order, names skipped at registration)."""
    text = (root / CHANNELS_CPP).read_text()
    pairs = re.findall(r"case DataCaptureChannel::(\w+):\s*return \"(\w+)\";", text)
    by_enum = dict(pairs)
    skipped = re.findall(r"channel == DataCaptureChannel::(\w+)\) continue", (root / BIND_CPP).read_text())
    return [name for _, name in pairs], {by_enum[e] for e in skipped}


def data_factory_hooks(root):
    """Every name the data factory binder registers."""
    channels, skipped = code_channels(root)
    text = (root / BIND_CPP).read_text()
    block = text[text.index("RegisterBuiltInViewMutationHooks() {"):]
    views = re.findall(r'\.Name = core::Name\("([\w.]+)"\)', block)
    return {f"data_capture.{c}" for c in channels if c not in skipped} | set(views)


def test_hook_files(root):
    """Every engine or program source that declares a test hook."""
    found = []
    for tree in sorted(root.glob("mono.*")):
        if tree.name in ("mono.vendor", "mono.build", "mono.tools"):
            continue
        for path in sorted(tree.rglob("*.[ch]pp")):
            parts = path.relative_to(tree).parts
            if "tests" in parts or "benchmarks" in parts:
                continue
            if TEST_HOOK.search(path.read_text(errors="replace")):
                found.append(path)
    return found


def registered_hooks(root, family):
    """Names one family registers in code."""
    if family["name"] == "data-factory":
        return data_factory_hooks(root)
    if family["name"] == "test":
        return {name for path in test_hook_files(root) for name in TEST_HOOK.findall(path.read_text(errors="replace"))}
    names = set()
    prefixes = "|".join(re.escape(prefix) for prefix in family["prefixes"])
    literal = re.compile(rf'"((?:{prefixes})[a-z0-9_.-]+)"')
    for site in family["sites"]:
        names |= set(literal.findall((root / site).read_text()))
    return names


def listed_hooks(data, family):
    """Names the toml lists for one family, data capture channels expanded."""
    names = []
    for hook in data["hook"]:
        if hook["family"] != family["name"]:
            continue
        if "channels" in hook:
            names += [f"data_capture.{channel['name']}" for channel in hook["channels"]]
        else:
            names.append(hook["name"])
    return names


def code_families(root):
    """Family names in `core::HookFamily` declaration order."""
    text = (root / FAMILIES_HPP).read_text()
    return re.findall(r'case HookFamily::\w+:\s*return "([\w-]+)";', text)


def check_registry(root, data):
    """Errors where the toml and the code disagree on which hooks exist."""
    errors = []
    families = {family["name"]: family for family in data["family"]}
    if list(families) != code_families(root):
        errors.append(f"families differ: toml {list(families)} code {code_families(root)}")
    for hook in data["hook"]:
        if hook["family"] not in families:
            errors.append(f"{hook['name']}: unknown family {hook['family']!r}")
    for family in families.values():
        for site in family["sites"]:
            if not (root / site).is_file():
                errors.append(f"{family['name']}: registration site is missing: {site}")
                return errors
        listed = listed_hooks(data, family)
        registered = registered_hooks(root, family)
        for name in sorted({name for name in listed if listed.count(name) > 1}):
            errors.append(f"{family['name']}: listed twice: {name}")
        for name in sorted(registered - set(listed)):
            errors.append(f"{family['name']}: registered in code, missing from {SOURCE}: {name}")
        for name in sorted(set(listed) - registered):
            errors.append(f"{family['name']}: in {SOURCE}, not registered in code: {name}")
        for name in sorted(registered | set(listed)):
            if not HOOK_NAME.fullmatch(name) or not name.startswith(tuple(family["prefixes"])):
                errors.append(f"{family['name']}: {name!r} is not <prefix><boundary> for {family['prefixes']}")
    for hook in data["hook"]:
        if "channels" in hook:
            in_toml = {channel["name"] for channel in hook.get("skipped", [])}
            _, in_code = code_channels(root)
            if in_toml != in_code:
                errors.append(f"skipped channels differ: toml {sorted(in_toml)} code {sorted(in_code)}")
    return errors


def preset_variable(presets, name, variable):
    """A cache variable's value in a configure preset, through `inherits`."""
    preset = presets[name]
    if variable in preset.get("cacheVariables", {}):
        return preset["cacheVariables"][variable]
    parents = preset.get("inherits", [])
    for parent in [parents] if isinstance(parents, str) else parents:
        value = preset_variable(presets, parent, variable)
        if value is not None:
            return value
    return None


def check_presets(root):
    """Errors where a shipped preset contains test hooks, or a test one does not."""
    presets = {p["name"]: p for p in json.loads((root / PRESETS).read_text())["configurePresets"]}
    errors = []
    for name in SHIPPED_PRESETS:
        if preset_variable(presets, name, "MONO_TEST_HOOKS") != "OFF":
            errors.append(f"preset {name} ships and must set MONO_TEST_HOOKS=OFF")
    for name in TEST_PRESETS:
        if preset_variable(presets, name, "MONO_TEST_HOOKS") == "OFF":
            errors.append(f"preset {name} runs tests or benchmarks and must keep MONO_TEST_HOOKS on")
    return errors


def check_programs(root, data, programs):
    """Errors where a built program contains the name of a test hook."""
    names = [name for family in data["family"] if family["name"] == "test" for name in registered_hooks(root, family)]
    if not names:
        return ["no test hook is registered, so a program without one proves nothing"]
    errors = []
    for program in programs:
        content = Path(program).read_bytes()
        errors += [f"{program} contains the test hook {name}" for name in sorted(names) if name.encode() in content]
    return errors


def is_registration(root, data, path):
    """Whether a repository path is one that can change the registry."""
    sites = {site for family in data["family"] for site in family["sites"]}
    if path in {SOURCE, PAGE, PRESETS, FAMILIES_HPP, CHANNELS_CPP, "scripts/checks/hooks-doc.py"} | sites:
        return True
    file = root / path
    return path.endswith(("pp",)) and file.is_file() and bool(TEST_HOOK.search(file.read_text(errors="replace")))


def limits(root, header):
    """(name, value, comment) for each MAX_ constant in a header."""
    text = (root / header).read_text()
    found = re.findall(r"((?:[ \t]*//[^\n]*\n)*)[ \t]*inline constexpr \w+ (MAX_\w+) = ([^;]+);", text)
    out = []
    for comment, name, value in found:
        lines = [line.strip().removeprefix("//").strip() for line in comment.strip().splitlines()]
        out.append((name, value.strip(), " ".join(lines)))
    return out


def para(text):
    return " ".join(text.split())


def render_hook(hook):
    """The section for one hook, or nothing when its table row says it all."""
    if "kind" not in hook:
        return []
    lines = ["", f"#### `{hook['name']}`", "", para(hook["summary"]), ""]
    for field in ("kind", "access", "node_kind", "registered", "admitted", "observed", "collected"):
        lines.append(f"- {field.replace('_', ' ').capitalize()}: {hook[field]}")
    if "mutates" in hook:
        lines.append("- Mutates: " + ", ".join(f"`{field}`" for field in hook["mutates"]))
    if "channels" in hook:
        lines += ["", "| Hook | Channel |", "|---|---|"]
        lines += [f"| `data_capture.{channel['name']}` | {channel['what']} |" for channel in hook["channels"]]
        lines += [f"| not registered: `{c['name']}` | {c['why']} |" for c in hook.get("skipped", [])]
    return lines


def render(root, data):
    lines = [
        "# Engine hooks",
        "",
        f"<!-- Generated by `just hooks` from {SOURCE}. Edit that file. -->",
        "",
        para(data["summary"]),
        "",
        "| Family | Hooks | In a shipped build | Turned on by |",
        "|---|---|---|---|",
    ]
    for family in data["family"]:
        count = len(listed_hooks(data, family))
        lines.append(f"| {family['name']} | {count} | {'yes' if family['shipped'] else 'no'} | {family['switch']} |")
    lines += ["", "## Rules", ""]
    lines += [f"- {rule['title']}. {para(rule['body'])}" for rule in data["rule"]]
    for family in data["family"]:
        # Plain paths: Doxygen indexes no sources or tests, so a link to one
        # would dangle on the docs site.
        lines += ["", f"## {family['name']}", "", para(family["summary"]), ""]
        if family["sites"]:
            lines.append("- Registered in: " + ", ".join(f"`{site}`" for site in family["sites"]))
        lines.append("- Read by: " + ", ".join(f"`{reader}`" for reader in family["readers"]))
        if family["tests"]:
            lines.append("- Tests: " + ", ".join(f"`{test}`" for test in family["tests"]))
        if "bench" in family:
            lines.append(f"- Benchmark: `{family['bench']}`")
        hooks = [hook for hook in data["hook"] if hook["family"] == family["name"]]
        if hooks:
            lines += ["", "| Hook | Boundary |", "|---|---|"]
            lines += [f"| `{hook['name']}` | {para(hook['boundary'])} |" for hook in hooks]
        for hook in hooks:
            lines += render_hook(hook)
        if "limits" in family:
            lines += ["", "### Limits", "", "| Constant | Value | Meaning |", "|---|---|---|"]
            lines += [f"| `{n}` | `{v}` | {c} |" for n, v, c in limits(root, family["limits"])]
    if planned := data.get("planned"):
        lines += ["", "## Planned cleanup", ""]
        lines += [f"- {item['title']}. {para(item['body'])}" for item in planned]
    return "\n".join(lines) + "\n"


def main(arguments=None, root=ROOT):
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--staged", nargs="*")
    parser.add_argument("--absent-from", nargs="+")
    args = parser.parse_args(arguments)
    data = tomllib.loads((root / SOURCE).read_text())
    page = root / PAGE

    if args.absent_from:
        errors = check_programs(root, data, args.absent_from)
    elif args.check:
        if args.staged is not None and not any(is_registration(root, data, path) for path in args.staged):
            return 0
        errors = check_registry(root, data) + check_presets(root)
        if not errors and (not page.exists() or page.read_text() != render(root, data)):
            errors.append(f"{PAGE} is stale; run `just hooks`")
    else:
        page.write_text(render(root, data))
        print(f"wrote {PAGE}")
        return 0
    for error in errors:
        print(f"hooks-check: {error}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
