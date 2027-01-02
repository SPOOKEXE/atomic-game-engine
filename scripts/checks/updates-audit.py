#!/usr/bin/env python3
"""Lists places that may do the same work in every frame although nothing changed.

    just updates-audit                          every first-party C++ source
    just updates-audit mono.engine/render       one folder or file
    just updates-audit --since v0.27.0 --top 30 only files changed since a git ref
    just updates-audit --rule rebuild --json    one rule, for a program to read

It reads C++ as text and needs no build. It can be wrong in both ways, so it never
fails and each line is a place to look at, not a verdict. The update profiler decides:
run the program, stand still, and see whether the place still runs (docs/PROFILING.md).

What it knows of a function:
- Systems (`scheduler.Add`), render nodes and a few names such as `Step` run in each
  frame or tick. What they call, by name, runs then too. The path is in the output.
- A guard is an `if`, a `return` or a comparison that names a revision, a version, a
  hash, a dirty flag or the like, or a walk over changed rows. A place behind one is
  left out, whether the guard is in the function or around its call.

Rules, the most telling first:
  world-loop       a loop over worlds, scenes or views does heavy work for each
  mark-all         a system writes, or may write, every row
  rebuild          a member list is emptied and filled again
  upload-all       a buffer or a texture is sent whole
  row-walk         every row of a component is looked at
  unmarked-system  a file has systems or render nodes and no mark of the profiler
"""

import argparse
import bisect
import json
import os
import re
import subprocess
import sys
from collections import defaultdict, deque
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP_FOLDERS = {
    "mono.vendor", "mono.tools", "mono.build", "mono.installer", "mono.complexsims", "mono.unified_tests",
    "tests", "benchmarks", "fuzz", "examples", "docs", "node_modules", "bindings",
}
RULES = {
    "world-loop": "one step for each world; gather in every world, then do the work in one batch",
    "mark-all": "no reader can trust the component's version after this; compare, then write by GetMutableImmediate",
    "rebuild": "filled again although no revision is compared; keep it, and touch the changed rows",
    "upload-all": "sent whole with no compare before; send the ranges that changed",
    "row-walk": "compare the component's version first, walk the changed rows, or keep a list by MembershipJournal",
    "unmarked-system": "the update profiler cannot say what is looked at here; add ENGINE_DELTA_ROWS",
}
BASE = {"world-loop": 5.0, "mark-all": 5.0, "rebuild": 5.0, "upload-all": 3.5, "row-walk": 3.5, "unmarked-system": 1.0}
MAXIMUM_HOPS = 5

# Comments and literals, longest forms first. A quote after a digit is a separator.
BLANKED = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<tag>[^()\s\\]{0,16})\(.*?\)(?P=tag)"|"(?:\\.|[^"\\\n])*"'
    r"|(?<![0-9A-Za-z_])'(?:\\.|[^'\\\n])+'",
    re.S,
)
GUARD_WORDS = (
    r"(?:Revision|Version|Hash|Signature|Stamp|Epoch|Generation|Dirty|Changed|Changes|Digest|Fingerprint|Stale"
    r"|Unchanged|Serial|Moved|Invalid|Pending|Settled|Owed|Fresh|Seen|Built|Cached|Reuse|Due|Matches|Layout"
    r"|Identity|Key|Same)"
)
GUARD_NAME = re.compile(rf"\b\w*{GUARD_WORDS}\w*\b|\b{GUARD_WORDS.lower()}\w*\b|\bmemcmp\b")
# `held.Tree != tree`: what was kept beside what is now, whatever it is called.
KEPT = re.compile(
    r"(?:\.|->)(\w+)\s*[!=]=\s*(\w+)\b|\b(\w+)\s*[!=]=\s*\w+(?:\.|->)(\w+)\b|\bexchange\s*\([^;]*\)\s*[!=]="
)
CONDITION = re.compile(r"\b(?:if|while|return)\b|[=!]=")
# Walking only what changed is the thing itself, not a compare before it.
DELTA_WALK = re.compile(r"\b(?:EachChanged\w*|ChangedEntitiesOf|TakeMembership|MembershipJournal|Remembered)\b")
MARK = re.compile(r"\bENGINE_DELTA(?:_ROWS)?\s*\(|\bDeltaProfile::Record\s*\(")

CONTROL = {"if", "for", "while", "switch", "catch", "return", "sizeof", "alignas", "decltype", "requires", "noexcept"}
CALL = re.compile(r"\b([A-Z]\w+)\s*(?:<[^<>;(){}]*>\s*)?\(")
ROOT_NAME = re.compile(
    r"^(?:Step|Tick|RunFrame|DrawFrame|RenderFrame|PresentFrame|TickAll|AdvanceFrame|UpdateFrame)$"
)
# Work of a moment, whoever calls it: nothing behind these runs in each frame.
ONCE_NAME = re.compile(
    r"^(?:Load|Open|Save|Import|Export|Init|Create|Make|Register|Reset|Destroy|Shutdown|Close|On[A-Z]|Parse|Decode"
    r"|Encode|Install|Start|Stop|Restore|Serialise|Serialize|Deserial|Undo|Redo|Apply[A-Z]\w*(?:Settings|Options)"
    r"|Add[A-Z]|Resize|Compile[A-Z]?\w*Shader|Read[A-Z]\w*File|Write[A-Z]\w*File|Release|Clear|Replay|Handle[A-Z]"
    r"|Toggle|Paste|Copy|Delete|Select|Describe|Format|Print|Log)"
)
SYSTEM = re.compile(r"\.\s*Add\w*\s*\(\s*(\"[ ]*\")\s*,\s*(?:\w+::)*Phase::\w+\s*,\s*")
NODE = re.compile(r"\bSet\s*\(\s*(?:\w+::)*Name\s*\([^)]*\)\s*,\s*&\s*(?:\w+::)*(\w+)\s*\)")
FOR = re.compile(r"\bfor\s*\(")
PLURAL = re.compile(r"\b(?:\w*Worlds|worlds|\w*Scenes|scenes|\w*Views|views|\w*Viewports|viewports|Runs|Extras|\w*Universe)\b")
ENTER = re.compile(r"(?:\.|->)\s*Enter\w*\s*\(")
# `Each<T>(`, `Query<T>().Without<U>().Each(`, and a query kept in a variable for later.
EACH = r"(?:Each|EachBatch|EachParallel|EachBatchParallel|EachBatchEntities\w*)\s*"
WALK = re.compile(
    r"(?:\.|->)\s*(?:template\s+)?(?:" + EACH + r"<(?P<each>[^;(){}]*)>\s*\("
    r"|Query\s*<(?P<query>[^;(){}]*)>\s*\(\)(?:\s*\.\s*With\w*\s*<[^;(){}]*>\s*\(\))*\s*(?:\.\s*" + EACH + r"\(|;))"
)
HEAVY = re.compile(
    r"(?:Collect|Gather|Build|Rebuild|Compile|Render|Extract|Prepare|Publish|Sync|Update|Simulate|Refresh"
    r"|Resolve|Record|Draw|Scan|Capture|Submit)[A-Z]"
)
CLEAR = re.compile(
    r"(?<![\w.>])((?:[A-Z]\w*|\w+(?=(?:\.|->)[A-Z]))(?:(?:\.|->)\w+)*)(?:\.|->)(?:clear\s*\(\s*\)|assign\s*\()"
)
FILL = r"(?:\.|->)(?:push_back|emplace_back|insert|emplace|try_emplace|insert_or_assign|append|append_range|insert_range)\s*\("
# Components that a large world has thousands of.
MANY = {
    "Hierarchy", "InstanceClass", "Transform", "PreviousTransform", "Collider", "Motion", "Bounds", "Visual", "RigidBody",
    "Simulated", "Light", "Sound", "Skeleton", "Bone", "CharacterLimb", "LuaSourceContainer", "Humanoid", "Tags",
}
MARK_ALL = re.compile(r"\b(MarkAllChanged)\s*<|\b(GetMutable|GetMutableImmediate)\s*<|\b(ResourceMutable)\s*<")
UPLOAD = re.compile(r"(?:\bgpu::|(?<![\w.:>]))(UploadBuffer|UploadTexture)\s*\(")


@dataclass
class Function:
    name: str
    path: str
    # Offsets of the body's braces in the file.
    start: int
    end: int
    system: str = ""
    # Functions it calls: name to whether every call stands behind a guard.
    calls: dict = field(default_factory=dict)
    # Whether it walks the rows of a store, itself or through what it calls: 1 when it does, 2 when
    # it walks a component of `MANY`.
    walks: int = 0


@dataclass
class Source:
    path: str
    raw: str
    text: str
    lines: list
    functions: list = field(default_factory=list)

    def line(self, offset):
        return bisect.bisect_right(self.lines, offset)


@dataclass
class Finding:
    path: str
    line: int
    rule: str
    function: str
    score: float
    detail: str
    reason: str
    runs: str


def strip(raw):
    """Blanks comments and literals. Quotes and every newline stay, so offsets stay too."""

    def blank(match):
        body = match.group(0)
        spaces = re.sub(r"[^\n]", " ", body)
        if body[0] in "\"'" and len(body) > 1:
            return body[0] + spaces[1:-1] + body[-1]
        return spaces

    text = BLANKED.sub(blank, raw)
    # A macro's body is no code of the function it stands beside.
    return re.sub(r"^[ \t]*#(?:[^\n]*\\\n)*[^\n]*", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.M)


def closing(text, at):
    """The offset of the bracket that closes the one at `at`, or the end of the text."""
    opening = text[at]
    closes = {"(": ")", "{": "}", "[": "]"}[opening]
    depth = 0
    for match in re.compile("[" + re.escape(opening + closes) + "]").finditer(text, at):
        depth += 1 if match.group(0) == opening else -1
        if depth == 0:
            return match.start()
    return len(text)


HEAD = re.compile(r"((?:[A-Za-z_]\w*\s*::\s*)*~?[A-Za-z_]\w*)\s*\(")


def function_name(head):
    """The name of the function whose body follows `head`, or nothing for another block."""
    head = head.strip()
    if re.match(r"(?:inline\s+)?(?:namespace|struct|class|union|enum|extern)\b", head) or "(" not in head:
        return ""
    head = re.sub(r"^(?:template\s*<.*?>\s*(?=[A-Za-z\[]))", "", head, flags=re.S)
    match = HEAD.search(head)
    if not match or match.group(1) in CONTROL or "=" in head[: match.start()]:
        return ""
    return re.sub(r"\s", "", match.group(1))


def find_functions(source):
    """Functions with a body, and the lambdas given to a scheduler as systems."""
    text = source.text
    at = head = 0
    for_brace = re.compile(r"[{};]")
    while match := for_brace.search(text, at):
        at = match.end()
        if match.group(0) != "{":
            head = at
            continue
        before = text[head : match.start()]
        # `Thing() : Member{1} {`: a brace after a member's name starts no body.
        if re.search(r"\)\s*(?:noexcept\s*)?:(?!:).*[\w>]\s*$", before, re.S):
            at = closing(text, match.start()) + 1
            continue
        name = function_name(before)
        if name:
            end = closing(text, match.start())
            source.functions.append(Function(name, source.path, match.start(), end))
            at = end + 1
        head = at

    systems = []
    for match in SYSTEM.finditer(text):
        name = source.raw[match.start(1) + 1 : match.end(1) - 1]
        begin = match.end()
        if text[begin : begin + 1] == "[":
            brace = text.find("{", closing(text, begin))
            if brace >= 0:
                systems.append(Function(f"system `{name}`", source.path, brace, closing(text, brace), name))
        elif called := re.match(r"&?\s*(?:\w+::)*(\w+)", text[begin:]):
            systems.append(Function(called.group(1), source.path, -1, -1, name))
    source.functions += [system for system in systems if system.start >= 0]
    return {system.name: system.system for system in systems}


def is_compare(condition):
    """Whether a condition compares what was kept with what is now."""
    if GUARD_NAME.search(condition):
        return True
    for match in KEPT.finditer(condition):
        one, other = (match.group(1) or match.group(3), match.group(2) or match.group(4))
        if one is None or one.lower() == other.lower():
            return True
    return False


def types_of(walk):
    """The components of a match of `WALK`, without namespaces."""
    listed = walk.group("each") or walk.group("query") or ""
    return [re.sub(r"\bconst\b|\s|\w+::", "", part) for part in listed.split(",") if part.strip()]


def is_long(walk):
    """Whether a walk may go over thousands of rows. Its rarest component decides that."""
    return MANY.issuperset(types_of(walk))


def is_guarded(text, start, at):
    """Whether a compare stands between `start` and `at` that could have skipped what is at `at`."""
    before = text[start:at]
    if DELTA_WALK.search(before):
        return True
    for line in re.split(r"[;{}]", before):
        if CONDITION.search(line) and is_compare(line):
            return True
    return False


def is_call_guarded(text, start, at):
    """The same for a call, by the conditions that enclose it and the returns before it."""
    before = text[start:at]
    for match in re.finditer(r"\bif\s*(?:constexpr\s*)?\(", before):
        close = closing(before, match.end() - 1)
        if not is_compare(before[match.end() : close]):
            continue
        rest = before[close + 1 :].lstrip()
        if re.match(r"\{?\s*(?:return|continue|break)\b", rest):
            return True
        # Does the block, or the single statement, reach as far as the call?
        body = len(before) - len(rest)
        if rest.startswith("{") and closing(before, body) >= len(before):
            return True
        if not rest.startswith("{") and ";" not in rest:
            return True
    return False


def find_calls(source, known):
    systems = [item for item in source.functions if item.system]
    for function in source.functions:
        for match in CALL.finditer(source.text, function.start, function.end):
            name = match.group(1)
            if name not in known:
                continue
            if not function.system and any(s.start <= match.start() < s.end for s in systems):
                continue
            if function.calls.get(name) is False:
                continue
            function.calls[name] = is_call_guarded(source.text, function.start, match.start())


def named_functions(sources):
    by_name = defaultdict(list)
    for source in sources:
        for function in source.functions:
            by_name[function.name.split("::")[-1]].append(function)
    return by_name


def called_by(function, by_name):
    """What a function may call without a guard, as pairs of a name and a function."""
    for name, guarded in function.calls.items():
        # Several functions of one name cannot be told apart here. The same file wins.
        named = by_name[name]
        if not guarded and not ONCE_NAME.match(name):
            here = [other for other in named if other.path == function.path]
            for other in here or (named if len(named) <= 2 else []):
                yield name, other


def find_walks(sources, by_name):
    """Notes which functions walk rows, up to three calls down."""
    for source in sources:
        for function in source.functions:
            function.walks = max(
                (
                    2 if is_long(match) else 1
                    for match in WALK.finditer(source.text, function.start, function.end)
                    if not is_guarded(source.text, function.start, match.start())
                ),
                default=0,
            )
    for _ in range(3):
        for source in sources:
            for function in source.functions:
                called = [other.walks for _, other in called_by(function, by_name)]
                function.walks = max([function.walks, *called])


def find_running(sources, roots, by_name):
    """Functions that run in each frame or tick, with the names on the way there."""
    running = {}
    queue = deque()

    def add(function, way):
        if id(function) not in running:
            running[id(function)] = way
            queue.append(function)

    for source in sources:
        for function in source.functions:
            short = function.name.split("::")[-1]
            if function.system:
                add(function, [function.name])
            elif short in roots:
                add(function, [f"{roots[short]} {short}"])
            elif ROOT_NAME.match(short) or "FrameGraph::BeginFrame" in source.text[function.start : function.end]:
                add(function, [short])
    while queue:
        function = queue.popleft()
        way = running[id(function)]
        if len(way) > MAXIMUM_HOPS:
            continue
        for name, other in called_by(function, by_name):
            add(other, way + [name])
    return running


def loop_body(text, at):
    """The bounds of the loop whose `for` is at `at`: its head, then its body."""
    open_ = text.index("(", at)
    close = closing(text, open_)
    body = close + 1
    while body < len(text) and text[body].isspace():
        body += 1
    end = closing(text, body) if text[body : body + 1] == "{" else text.find(";", body)
    return open_, close, body, end


def in_loops(text, start, at):
    """The innermost loop or `Each` that holds `at`, as `Each`, `for` or nothing."""
    best, kind = -1, ""
    for match in FOR.finditer(text, start, at):
        _, _, body, end = loop_body(text, match.start())
        if body <= at < end and match.start() > best:
            best, kind = match.start(), "for"
    for match in WALK.finditer(text, start, at):
        if text[match.end() - 1] == "(" and closing(text, match.end() - 1) > at and match.start() > best:
            best, kind = match.start(), "Each"
    return kind


def scan_function(source, function, way, is_system, by_name, out):
    text, start, end = source.text, function.start, function.end
    walkers = {}
    for name, other in called_by(function, by_name):
        if other.walks:
            walkers[name] = max(other.walks, walkers.get(name, 0))
    marked = bool(MARK.search(text, start, end))

    def add(rule, at, extra, detail):
        score = BASE[rule] + extra - 0.6 * (len(way) - 1) - (1.5 if marked else 0)
        out.append(
            Finding(
                source.path, source.line(at), rule, function.name, round(score, 1), detail, RULES[rule],
                " > ".join(way),
            )
        )

    for match in FOR.finditer(text, start, end):
        open_, close, body, stop = loop_body(text, match.start())
        if stop > end or not PLURAL.search(text, open_, close) or is_guarded(text, start, match.start()):
            continue
        enters = ENTER.search(text, body, stop)
        heavy = [
            m for m in CALL.finditer(text, body, stop)
            if (m.group(1) in walkers or HEAVY.match(m.group(1))) and not is_guarded(text, body, m.start())
        ]
        deep = [m for m in heavy if m.group(1) in walkers]
        walks = [m for m in WALK.finditer(text, body, stop) if not is_guarded(text, body, m.start())]
        if enters and is_guarded(text, body, enters.start()):
            enters = None
        if not enters and not heavy and not walks:
            continue
        what = ["enters the world"] if enters else []
        what += ["walks its rows"] if walks else []
        what += ["calls " + ", ".join(dict.fromkeys(m.group(1) for m in (deep or heavy)[:3]))] if heavy else []
        what[-1] += ", which walks rows" if deep else ""
        # To enter a world and look at one resource costs little. To walk its rows is the thing.
        if walks or deep:
            extra = max([walkers[m.group(1)] for m in deep] + [2 if is_long(m) else 1 for m in walks])
        else:
            extra = 0 if heavy and enters else -2
        add("world-loop", match.start(), extra, "each turn " + " and ".join(what))

    seen, filled = set(), []
    for match in CLEAR.finditer(text, start, end):
        name = match.group(1)
        if name in seen or is_guarded(text, start, match.start()):
            continue
        fill = re.compile(r"(?<![\w.>])" + re.escape(name) + FILL).search(text, match.end(), end)
        kind = in_loops(text, start, fill.start()) if fill else ""
        # Emptied inside a loop: a scratch list of that turn.
        if not kind or in_loops(text, start, match.start()) or is_guarded(text, match.end(), fill.start()):
            continue
        seen.add(name)
        filled.append((match.start(), name, kind))
    if filled:
        rows = [item for item in filled if item[2] == "Each"]
        at = (rows or filled)[0][0]
        names = ", ".join(f"`{name}`" for _, name, _ in filled[:3]) + (" and more" if len(filled) > 3 else "")
        add("rebuild", at, 1.5 if rows else -1.5, f"{names} from {'the rows of the store' if rows else 'a loop'}")

    if is_system or len(way) <= 2:
        lines_near = 5
        seen = set()
        for match in MARK_ALL.finditer(text, start, end):
            kind = next(filter(None, match.groups()))
            first = text.rfind("\n", 0, match.start())
            for _ in range(lines_near):
                first = max(text.rfind("\n", 0, first), start)
            last = match.end()
            for _ in range(lines_near):
                last = text.find("\n", last + 1)
                last = end if last < 0 else min(last, end)
            near = text[first:last]
            if re.search(r"[=!]=(?!\s*(?:nullptr|NULL_ENTITY))|<=>", near) or is_guarded(text, start, match.start()):
                continue
            loop = in_loops(text, start, match.start())
            if kind != "MarkAllChanged" and kind != "ResourceMutable" and not loop:
                continue
            type_ = re.match(r"[^>;(]*", text[match.end() :]).group(0).strip()
            if (kind, type_) in seen:
                continue
            seen.add((kind, type_))
            # A plain loop goes over a list that something chose, so perhaps only the rows that need it.
            extra = {"MarkAllChanged": 3, "ResourceMutable": -4}.get(kind, 0 if loop == "Each" else -1.5)
            add("mark-all", match.start(), extra, f"`{kind}<{type_}>`" + (" for each row" if loop else ""))
        for match in WALK.finditer(text, start, end):
            types = [part.strip() for part in (match.group("each") or match.group("query") or "").split(",")]
            written = [part for part in types if part and "const" not in part and re.match(r"[\w:]+$", part)]
            if not written or is_guarded(text, start, match.start()):
                continue
            key = ("walk", tuple(written))
            if key in seen:
                continue
            seen.add(key)
            add(
                "mark-all", match.start(), 0 if is_long(match) else -1.5,
                "walks `" + "`, `".join(written) + "` as mutable, so its readers must compare every row",
            )

    reported = [item for item in out if item.path == source.path and item.rule in ("world-loop", "rebuild", "mark-all")]
    walks = [
        match for match in WALK.finditer(text, start, end)
        if not is_guarded(text, start, match.start())
        and not any(source.line(match.start()) - item.line in range(12) for item in reported)
    ]
    if walks:
        walks.sort(key=lambda walk: (not is_long(walk), walk.start()))
        add(
            "row-walk", walks[0].start(), (1.5 if is_long(walks[0]) else 0) + 0.3 * min(len(walks) - 1, 3),
            f"{len(walks)} walk{'s' if len(walks) > 1 else ''} over `{', '.join(types_of(walks[0]))}`",
        )

    uploads = [m for m in UPLOAD.finditer(text, start, end) if not is_guarded(text, start, m.start())]
    if uploads:
        looped = bool(in_loops(text, start, uploads[0].start()))
        # What makes its texture in the same place fills it once.
        made = bool(re.search(r"\bCreateTexture\s*\(|\bReleaseTransferBuffer\s*\(", text[start:end]))
        add(
            "upload-all", uploads[0].start(), (0.5 if looped else 0) - (2.5 if made else 0),
            f"{len(uploads)} {'copies' if len(uploads) > 1 else 'copy'} to the card with `{uploads[0].group(1)}`",
        )


def scan(sources, chosen=None):
    """Every finding in the `chosen` paths, the most suspicious first. All sources feed the call paths."""
    roots, known = {}, set()
    for source in sources:
        for name, system in find_functions(source).items():
            if not name.startswith("system "):
                roots[name] = f"system `{system}`:"
        for match in NODE.finditer(source.text):
            roots[match.group(1)] = "render node"
        known.update(function.name.split("::")[-1] for function in source.functions)
    for source in sources:
        find_calls(source, known)
    by_name = named_functions(sources)
    find_walks(sources, by_name)
    running = find_running(sources, roots, by_name)

    findings = []
    for source in sources:
        if chosen is not None and source.path not in chosen:
            continue
        for function in source.functions:
            way = running.get(id(function))
            if way:
                is_system = bool(function.system) or way[0].startswith("system") and len(way) == 1
                scan_function(source, function, way, is_system, by_name, findings)
        systems = [function for function in source.functions if function.system]
        nodes = list(NODE.finditer(source.text))
        if (systems or nodes) and not MARK.search(source.text):
            at = systems[0].start if systems else nodes[0].start()
            count = f"{len(systems)} system(s)" if systems else f"{len(nodes)} render node(s)"
            findings.append(
                Finding(
                    source.path, source.line(at), "unmarked-system", "the file",
                    round(BASE["unmarked-system"] + 0.1 * min(len(systems) + len(nodes), 9), 1),
                    count + " and no mark", RULES["unmarked-system"], "",
                )
            )
    # A lambda inside a function that also runs is seen twice.
    unique = {}
    for finding in sorted(findings, key=lambda f: (-f.score, f.path, f.line)):
        unique.setdefault((finding.path, finding.line, finding.rule), finding)
    return list(unique.values())


def make_source(path, raw):
    text = strip(raw)
    return Source(path, raw, text, [0] + [m.end() for m in re.finditer("\n", raw)])


def read_tree(root):
    sources = []
    for top in sorted(root.iterdir()):
        if not top.is_dir() or top.name in SKIP_FOLDERS or top.name.startswith(".") or not top.name.startswith("mono."):
            continue
        for folder, folders, files in os.walk(top):
            folders[:] = sorted(f for f in folders if f not in SKIP_FOLDERS and not f.startswith("."))
            for name in sorted(files):
                if name.endswith((".cpp", ".hpp", ".inl", ".h")):
                    path = Path(folder) / name
                    sources.append(
                        make_source(path.relative_to(root).as_posix(), path.read_text("utf-8", "replace"))
                    )
    return sources


def changed_since(root, ref):
    """Files that differ from `ref` in the working tree, new ones too."""

    def git(*arguments):
        return subprocess.run(["git", *arguments], cwd=root, capture_output=True, text=True)

    # A release is a tag, and here often a branch of the same name as well.
    tag = f"refs/tags/{ref}"
    if git("rev-parse", "--verify", "--quiet", tag).returncode:
        tag = ref
    difference = git("diff", "--name-only", tag, "--")
    if difference.returncode:
        sys.exit("updates-audit: " + difference.stderr.strip())
    new = git("ls-files", "--others", "--exclude-standard")
    return set(difference.stdout.splitlines()) | set(new.stdout.splitlines())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="*", help="folders or files to report on; the whole tree feeds the call paths")
    parser.add_argument("--since", metavar="REF", help="only files that differ from this git ref")
    parser.add_argument("--rule", action="append", choices=list(RULES), help="only this rule; may be repeated")
    parser.add_argument("--top", type=int, default=60, metavar="N", help="findings to print, 0 for all (default 60)")
    parser.add_argument("--json", action="store_true", help="every field, as JSON")
    parser.add_argument("--root", type=Path, default=ROOT, help=argparse.SUPPRESS)
    options = parser.parse_args()

    root = options.root.resolve()
    sources = read_tree(root)
    if not sources:
        sys.exit(f"updates-audit: no first-party sources under {root}")
    chosen = {source.path for source in sources}
    if options.paths:
        wanted = []
        for given in options.paths:
            path = (Path.cwd() / given).resolve()
            path = path if path.exists() else (root / given).resolve()
            if not path.exists() or not path.is_relative_to(root):
                sys.exit(f"updates-audit: no such path in the repository: {given}")
            wanted.append(path.relative_to(root).as_posix())
        chosen = {p for p in chosen if any(w == "." or p == w or p.startswith(w + "/") for w in wanted)}
    if options.since:
        chosen &= changed_since(root, options.since)

    findings = [f for f in scan(sources, chosen) if not options.rule or f.rule in options.rule]
    shown = findings[: options.top] if options.top > 0 else findings
    if options.json:
        print(json.dumps([vars(finding) for finding in shown], indent=2))
        return
    for finding in shown:
        print(f"{finding.path}:{finding.line}: {finding.rule}: {finding.function}: {finding.detail}")
        print(f"    {finding.reason}" + (f"\n    runs by {finding.runs}" if finding.runs else ""))
    print(
        f"updates-audit: {len(findings)} place(s) to look at in {len(chosen)} file(s), {len(shown)} shown, "
        "the most suspicious first. Text can mislead: let the update profiler decide.",
        file=sys.stderr,
    )


if __name__ == "__main__":
    main()
