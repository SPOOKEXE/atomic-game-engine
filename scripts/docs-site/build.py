#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["markdown-it-py==4.0.0", "pygments==2.19.2"]
# ///
"""Builds the documentation site, or checks what it is made from.

Usage:
    build.py --out FOLDER              write the site
    build.py --check                   report every gap, dead link and page with no place
    build.py --examples FOLDER         write each reference example as a script to type check

The sidebar comes from `docs/site.toml`, the reference from the files `api.py` names,
the module pages from the checked-in graph and each module's AGENTS.md. The C++ pages
are Doxygen's, under `cpp/` in the same folder; `just docs` builds both.
"""

import argparse
import html
import json
import os
import re
import shutil
import subprocess
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from api import Api  # noqa: E402
from markdown import SOURCE, Renderer, plain_text, summary_of  # noqa: E402
from reference import KIND_WORD, Reference  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
THEME = Path(__file__).resolve().parent / "theme"
GRAPH = "mono.tools/architecture/expected_graph.json"
FONTS = ("Inter.ttf", "JetBrainsMono.ttf")
E = html.escape

# Files under docs/ that are read by a program or by nobody.
UNLISTED = {"docs/engine/network-profiles.txt"}

LAYERS = (
    ("Modules: foundations, L1 to L4", range(0, 5)),
    ("Modules: scene and simulation, L5 to L8", range(5, 9)),
    ("Modules: content and scripts, L9 to L11", range(9, 12)),
    ("Modules: runtime, L12 and up", range(12, 99)),
)


@dataclass
class Page:
    url: str
    title: str
    tab: str
    # The file the text is in, relative to the repository. Empty for a made page.
    source: str = ""
    summary: str = ""
    group: str = ""
    row_ids: bool = False
    body: str = ""
    headings: list[tuple[int, str, str]] = field(default_factory=list)
    kind: str = "page"


@dataclass
class NavGroup:
    title: str
    pages: list[Page]


class Site:
    def __init__(self) -> None:
        self.api = Api(ROOT)
        self.render = Renderer(ROOT, self.api)
        self.reference = Reference(self.api, self.render)
        self.problems: list[str] = []
        self.tabs: list[tuple[str, str, list[NavGroup]]] = []
        self.pages: dict[str, Page] = {}
        self.modules: dict[str, dict] = {}
        self.version = (ROOT / "VERSION").read_text().strip()
        self._read_sidebar()
        self._add_reference()

    # -- the sidebar -----------------------------------------------------------

    def _page(self, tab: str, file: str, row: dict) -> Page | None:
        path = ROOT / file
        if not path.is_file():
            self.problems.append(f"docs/site.toml: {file} does not exist")
            return None
        text = path.read_text()
        heading = re.search(r"^#\s+(.+?)\s*(?:\{#.*\})?$", text, re.MULTILINE)
        if not text.strip():
            return None
        title = row.get("title") or (plain_text(heading[1]) if heading else path.stem)
        # A README or index is known by its folder.
        stem = path.parent.name if path.stem in ("README", "index", "SKILL", "AGENTS") and path.parent != ROOT else path.stem
        name = re.sub(r"[^a-z0-9]+", "-", stem.lower()).strip("-")
        url = f"{tab}/{name}.html"
        if url in self.pages:
            url = f"{tab}/{re.sub(r'[^a-z0-9]+', '-', str(Path(file).with_suffix('')).lower()).strip('-')}.html"
        page = Page(url, title, tab, file, summary_of(text), row_ids=row.get("row_ids", False))
        self.pages[url] = page
        self.render.urls[file] = url
        return page

    def _read_sidebar(self) -> None:
        data = tomllib.loads((ROOT / "docs/site.toml").read_text())
        named = {
            row["file"] for tab in data["tab"] for group in tab["group"] for row in group.get("pages", []) if "file" in row
        }
        for tab in data["tab"]:
            groups: list[NavGroup] = []
            for group in tab["group"]:
                if group.get("modules"):
                    groups += self._module_groups(tab["id"])
                    continue
                pages = []
                for row in [*group.get("pages", []), *([{"glob": group["glob"]}] if "glob" in group else [])]:
                    if "file" in row:
                        files = [row["file"]]
                    else:
                        files = sorted(str(path.relative_to(ROOT)) for path in ROOT.glob(row["glob"]))
                        files = [file for file in files if file not in named and file not in self.render.urls]
                    pages += [page for page in (self._page(tab["id"], file, row) for file in files) if page]
                for page in pages:
                    page.group = group["title"]
                if pages:
                    groups.append(NavGroup(group["title"], pages))
            self.tabs.append((tab["id"], tab["title"], groups))

        for file in sorted([*ROOT.glob("docs/**/*.md"), *ROOT.glob("skills/**/*.md")]):
            name = str(file.relative_to(ROOT))
            if name not in self.render.urls and name not in UNLISTED and file.read_text().strip():
                self.problems.append(f"{name}: in no group of docs/site.toml")

    def _module_groups(self, tab: str) -> list[NavGroup]:
        """A page for each module and program of the graph, by layer."""
        graph = json.loads((ROOT / GRAPH).read_text())
        rows = {**graph["modules"], **graph["programs"]}
        groups = [NavGroup(title, []) for title, _ in LAYERS] + [NavGroup("Programs", []), NavGroup("Tools", [])]
        for name, data in sorted(rows.items()):
            folder = next(
                (path for path in (f"mono.engine/{name}", f"mono.{name}", f"mono.tools/{name}") if (ROOT / path).is_dir()), ""
            )
            guide = f"{folder}/AGENTS.md" if folder and (ROOT / folder / "AGENTS.md").is_file() else ""
            text = (ROOT / guide).read_text() if guide else ""
            page = Page(f"{tab}/modules/{name}.html", name, tab, guide, summary_of(text), kind="module")
            self.modules[page.url] = {**data, "name": name, "folder": folder}
            self.pages[page.url] = page
            if guide:
                self.render.urls[guide] = page.url
            if "layer" in data:
                index = next(index for index, (_, layers) in enumerate(LAYERS) if data["layer"] in layers)
            else:
                index = len(LAYERS) + (0 if name in graph["programs"] else 1)
            groups[index].pages.append(page)
            page.group = groups[index].title
        # Folders with rules of their own that are no target of the graph.
        for guide in ("mono.engine/AGENTS.md", "mono.tools/AGENTS.md", "mono.browserclient/AGENTS.md", "mono.complexsims/AGENTS.md", "mono.tools/docgen/AGENTS.md", "mono.studio/AGENTS.md", "mono.installer/AGENTS.md"):
            if guide in self.render.urls or not (ROOT / guide).is_file():
                continue
            name = str(Path(guide).parent)
            page = Page(f"{tab}/modules/{name.replace('/', '-')}.html", name, tab, guide, summary_of((ROOT / guide).read_text()), kind="module")
            self.modules[page.url] = {"name": name, "folder": name}
            self.pages[page.url] = page
            self.render.urls[guide] = page.url
            target = 0 if name == "mono.engine" else 5 if "tools" in name else 4
            groups[target].pages.insert(0, page)
            page.group = groups[target].title
        return [group for group in groups if group.pages]

    def _add_reference(self) -> None:
        tab, groups = "reference", []

        def made(url: str, title: str, summary: str) -> Page:
            page = Page(url, title, tab, summary=summary, group="Reference")
            self.pages[url] = page
            return page

        count = lambda *kinds: sum(entry.kind in kinds for entry in self.api.entries.values())
        self.counts = {"class": count("class"), "datatype": count("datatype"), "enum": count("enum"), "library": count("library")}
        lists = [
            made("reference/index.html", "Overview", "Every name a script can use, by area."),
            made("reference/classes.html", "Classes and services", "Every class and service, by area."),
            made("reference/datatypes.html", "Value types", "Values such as `Vector3` and `CFrame`."),
            made("reference/enums.html", "Enums", "Every enum, by area."),
            made("reference/libraries.html", "Libraries", "`task`, `math`, `debug` and the others."),
            made("reference/globals.html", "Globals", "Names every script has."),
            made("reference/types.html", "Types", "Tables and unions that methods take and return."),
            made("reference/signals.html", "Signals", "What each event gives to the function you connect."),
            made("reference/changes.html", "Changes by release", "What each release added to the script API and removed."),
        ]
        groups.append(NavGroup("Reference", lists))
        order = ("class", "datatype", "library", "enum")
        for group in self.api.groups:
            pages = []
            for entry in sorted(group.entries, key=lambda row: (order.index(row.kind), row.name)):
                page = Page(entry.url, entry.name, tab, summary=plain_text(entry.summary), group=group.title, kind=KIND_WORD[entry.kind])
                self.pages[page.url] = page
                pages.append(page)
            if pages:
                groups.append(NavGroup(group.title, pages))
        self.tabs.insert(2, (tab, "Reference", groups))

    # -- bodies ----------------------------------------------------------------

    def write_bodies(self) -> None:
        """Every page's HTML. Guides come first, so that a class can list the ones that name it."""
        self.reference.titles = {page.url: page.title for page in self.pages.values()}
        for page in self.pages.values():
            if not page.source:
                continue
            page.body, page.headings = self.render.text((ROOT / page.source).read_text(), page.source, page.url, page.row_ids)
        for url, data in self.modules.items():
            self._module(self.pages[url], data)
        # A page of code for each example a page links to; new ones have no links.
        for file in sorted(self.render.scripts):
            url = self.render.urls[file]
            text = (ROOT / file).read_text()
            page = Page(url, Path(file).name, "learn", file, f"Example script {Path(file).name}.", "Examples", kind="example")
            language = "luau" if file.endswith(".luau") else "javascript"
            page.body = f"<h1>{E(page.title)}</h1>\n<p class=\"lead\">Play it: <code>just run --script {E(file)}</code></p>\n" + self.render.code(text, language, url)
            self.pages[url] = page

        for entry in self.api.entries.values():
            if entry.url in self.pages:
                self.pages[entry.url].body, self.pages[entry.url].headings = self.reference.page(entry)
        counts = self.counts
        made = {
            "reference/classes.html": lambda url: self.reference.index(url, ("class",), "Classes and services", f"{counts['class']} classes and services, by area."),
            "reference/datatypes.html": lambda url: self.reference.index(url, ("datatype",), "Value types", f"{counts['datatype']} types of value and of object that are not instances."),
            "reference/enums.html": lambda url: self.reference.index(url, ("enum",), "Enums", f"{counts['enum']} enums, by the area that uses them."),
            "reference/libraries.html": lambda url: self.reference.index(url, ("library",), "Libraries", "Tables of functions that every script has."),
            "reference/globals.html": self.reference.globals,
            "reference/types.html": self.reference.types,
            "reference/signals.html": self.reference.signals,
            "reference/changes.html": self.reference.changes,
            "reference/index.html": self._reference_home,
        }
        for url, make in made.items():
            self.pages[url].body, self.pages[url].headings = make(url)
            self.render.anchors[url] = {anchor for _, anchor, _ in self.pages[url].headings}

    def _reference_home(self, url: str) -> tuple[str, list]:
        counts, link = self.counts, lambda target: Renderer.relative(target, url)
        tabs = "".join(
            f'<a href="{link(f"reference/{file}.html")}">{title}<span>{number}</span></a>'
            for file, title, number in (
                ("classes", "Classes and services", counts["class"]),
                ("datatypes", "Value types", counts["datatype"]),
                ("enums", "Enums", counts["enum"]),
                ("libraries", "Libraries", counts["library"]),
                ("globals", "Globals", len(self.api.globals)),
                ("types", "Types", len(self.api.types)),
                ("signals", "Signals", len(self.api.signals)),
            )
        )
        out = [
            "<h1>Script reference</h1>\n<p class=\"lead\">Every name a Luau or JavaScript game script can use. It is made from the engine's own class table, so it "
            f"lists what this version has and nothing else.</p>\n<nav class=\"counts\">{tabs}</nav>\n"
        ]
        headings = []
        for group in self.api.groups:
            headings.append((2, group.slug, group.title))
            out.append(f'<h2 id="{group.slug}">{E(group.title)}</h2>\n<p>{self.render.inline(group.summary, "docs/api", url)}</p>\n')
            for kinds in (("class",), ("datatype", "library"), ("enum",)):
                rows = sorted((entry for entry in group.entries if entry.kind in kinds), key=lambda row: row.name)
                if rows:
                    css = "names enums" if kinds == ("enum",) else "names"
                    out.append(f'<ul class="{css}">' + "".join(f"<li>{self.reference.link(entry, url)}</li>" for entry in rows) + "</ul>\n")
        return "".join(out), headings

    def _module(self, page: Page, data: dict) -> None:
        """The facts of the graph above what the module's own guide says."""
        graph = {info["name"]: url for url, info in self.modules.items()}
        links = lambda names: ", ".join(f'<a href="{Renderer.relative(graph[name], page.url)}">{E(name)}</a>' if name in graph else E(name) for name in names) or "nothing"
        rows = []
        if "tier" in data:
            rows.append(("Tier", E(data["tier"]) + (f", layer {data['layer']}" if "layer" in data else "")))
            rows.append(("Links", links(data["links"])))
            users = sorted(info["name"] for info in self.modules.values() if data["name"] in info.get("links", []))
            rows.append(("Used by", links(users)))
        if data["folder"]:
            rows.append(("Source", f'<a href="{SOURCE}{data["folder"]}"><code>{E(data["folder"])}</code></a>'))
            more = [(url, other.title) for url, other in self.pages.items() if other.source.startswith(data["folder"] + "/docs/")]
            if more:
                rows.append(("Guides", ", ".join(f'<a href="{Renderer.relative(url, page.url)}">{E(title)}</a>' for url, title in more)))
        name = data["name"].replace("_", "__")
        if (self.out / "cpp" / f"namespaceengine_1_1{name}.html").is_file():
            rows.append(("C++ API", f'<a href="{Renderer.relative(f"cpp/namespaceengine_1_1{name}.html", page.url)}"><code>engine::{E(data["name"])}</code></a>'))
        facts = '<table class="facts">' + "".join(f"<tr><th>{name}</th><td>{value}</td></tr>" for name, value in rows) + "</table>\n"
        body = re.sub(r"\A\s*<h1[^>]*>.*?</h1>\s*", "", page.body, flags=re.DOTALL)
        page.body = f"<h1>{E(page.title)}<span class=\"kind\">module</span></h1>\n{facts}{body}"
        page.headings = [row for row in page.headings if row[0] > 1]

    # -- the pages round them --------------------------------------------------

    def frame(self, page: Page, order: list[Page]) -> str:
        root = "../" * page.url.count("/") or "./"
        tabs = "".join(
            f'<a href="{root}{groups[0].pages[0].url}"{" aria-current=true" if ident == page.tab else ""}>{E(title)}</a>'
            for ident, title, groups in self.tabs
        )
        if self.has_cpp:
            tabs += f'<a href="{root}cpp/index.html">C++ API</a>'
        contents = "".join(
            f'<li class="l{level}"><a href="#{E(anchor)}">{E(title)}</a></li>' for level, anchor, title in page.headings if level in (2, 3)
        )
        contents = f'<nav class="contents" aria-label="On this page"><p>On this page</p><ul>{contents}</ul></nav>' if page.headings else ""
        foot = []
        if page in order:
            index = order.index(page)
            if index:
                foot.append(f'<a rel="prev" href="{Renderer.relative(order[index - 1].url, page.url)}"><span>Previous</span>{E(order[index - 1].title)}</a>')
            if index + 1 < len(order):
                foot.append(f'<a rel="next" href="{Renderer.relative(order[index + 1].url, page.url)}"><span>Next</span>{E(order[index + 1].title)}</a>')
        source = f'<p class="source">Text of this page: <a href="{SOURCE}{E(page.source)}"><code>{E(page.source)}</code></a></p>' if page.source else ""
        crumb = f'<p class="crumb">{E(page.group)}</p>' if page.group else ""
        description = E(page.summary, quote=True)
        return f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{E(page.title)} | Atomic</title>
<meta name="description" content="{description}">
<link rel="icon" href="{root}assets/icon.png">
<link rel="stylesheet" href="{root}assets/style.css">
</head>
<body data-root="{root}" data-url="{E(page.url)}" data-tab="{page.tab}">
<a class="skip" href="#content">Skip to content</a>
<header>
<button class="menu" type="button" aria-expanded="false" aria-controls="side">Menu</button>
<a class="brand" href="{root}index.html"><img src="{root}assets/icon.png" alt="" width="20" height="20">Atomic<span>{E(self.version)}</span></a>
<nav aria-label="Sections">{tabs}</nav>
</header>
<aside id="side">
<div class="search"><input id="search" type="search" placeholder="Search" aria-label="Search the documentation" autocomplete="off" spellcheck="false"><kbd>/</kbd></div>
<div id="results" hidden></div>
<nav id="tree" aria-label="Pages"><noscript><a href="{root}index.html">All pages</a></noscript></nav>
</aside>
<script src="{root}assets/nav.js"></script>
<script src="{root}assets/site.js"></script>
<main id="content">
<article>
{crumb}{page.body}
<footer>{source}<div class="turn">{"".join(foot)}</div></footer>
</article>
{contents}
</main>
</body>
</html>
"""

    def _home(self) -> Page:
        """The front page: the whole site at a glance."""
        url, out = "index.html", []
        link = lambda target, text: f'<a href="{target}">{E(text)}</a>'
        out.append(
            "<h1>Atomic Game Engine</h1>\n<p class=\"lead\">A C++ engine for games written in Luau or JavaScript. Scripts work on a tree of instances, as on Roblox. "
            "The engine keeps it in an entity store, and one script runs in the client, the server and Studio.</p>\n"
            + self.render.code("just setup\njust build\njust run --script skills/atomic-engine/examples/FirstGame.luau", "shell", url)
        )
        def block(title: str, target: str, body: str) -> str:
            return f'<section><h2>{link(target, title)}</h2>{body}</section>'
        listed = lambda pages: "<ul>" + "".join(f"<li>{link(page.url, page.title)}</li>" for page in pages) + "</ul>"

        by_tab = {ident: groups for ident, _, groups in self.tabs}
        out.append('<div class="home">')
        for ident in ("learn", "reference", "guides", "engine", "project"):
            for group in by_tab[ident]:
                if group.title.startswith(("Modules", "Tools", "Programs", "System plans", "Future", "Feature map: ")):
                    continue
                if ident == "reference" and group.title != "Reference":
                    continue
                out.append(block(group.title, group.pages[0].url, listed(group.pages)))
        out.append("</div>\n<h2 id=\"classes\">Script reference by area</h2>\n<table class=\"summary areas\">")
        for group in self.api.groups:
            names = [entry for entry in group.entries if entry.kind != "enum"]
            shown = ", ".join(link(entry.url, entry.name) for entry in names[:9])
            more = f' <a class="more" href="reference/index.html#{group.slug}">{len(names) - 9} more</a>' if len(names) > 9 else ""
            out.append(f'<tr><td class="name"><a href="reference/index.html#{group.slug}">{E(group.title)}</a></td><td>{shown}{more}</td></tr>')
        out.append("</table>\n")
        return Page(url, "Atomic Game Engine", "", summary="Documentation of the Atomic game engine.", body="".join(out))

    # -- search ----------------------------------------------------------------

    def _search(self) -> list[list[str]]:
        """Rows of [name, kind, where, URL, text], best kinds first."""
        rows = []
        for entry in self.api.entries.values():
            if entry.group is None:
                continue
            word = "service" if entry.service else KIND_WORD[entry.kind]
            name = f"Enum.{entry.name}" if entry.kind == "enum" else entry.name
            rows.append([name, word, entry.group.title, entry.url, plain_text(entry.summary)])
            seen = set()
            for member in entry.members:
                if member.kind == "operator" or member.name in seen:
                    continue
                seen.add(member.name)
                text = re.split(r"(?<=[.!?])\s", plain_text(member.text), maxsplit=1)[0]
                rows.append([member.name, member.kind, entry.name, f"{entry.url}#{member.name}", text[:140]])
            rows += [[item, "item", f"Enum.{entry.name}", f"{entry.url}#{item}", plain_text(text)[:140]] for item, _, text in entry.items]
        for name, (_, text) in self.api.globals.items():
            rows.append([name, "global", "Globals", f"reference/globals.html#{name}", plain_text(text)[:140]])
        for data, text in self.api.types:
            rows.append([data["name"], "table", "Types", f"reference/types.html#{data['name']}", plain_text(text)[:140]])
        for page in self.pages.values():
            if page.tab == "reference":
                if page.group == "Reference":
                    rows.append([page.title, "list", page.group, page.url, plain_text(page.summary)])
                continue
            kind = {"learn": "learn", "guides": "guide", "engine": "engine", "project": "project"}[page.tab]
            if page.kind in ("example", "module"):
                kind = page.kind
            rows.append([page.title, kind, page.group, page.url, page.summary[:140]])
            # A plan's headings would drown those of the guides.
            if page.group in ("System plans", "Future work") or page.kind == "example":
                continue
            rows += [[title, kind, page.title, f"{page.url}#{anchor}", ""] for level, anchor, title in page.headings if level in (2, 3)]
        return rows

    # -- output ----------------------------------------------------------------

    def write(self, out: Path) -> None:
        self.out = out
        self.has_cpp = (out / "cpp" / "index.html").is_file()
        self.write_bodies()
        home = self._home()

        # Everything but Doxygen's half is this build's to replace.
        out.mkdir(parents=True, exist_ok=True)
        for old in out.iterdir():
            if old.name != "cpp":
                shutil.rmtree(old) if old.is_dir() else old.unlink()
        assets = out / "assets"
        assets.mkdir()
        for file in THEME.iterdir():
            shutil.copy(file, assets / file.name)
        for font in FONTS:
            shutil.copy(ROOT / "mono.vendor/fonts" / font, assets / font)
        shutil.copy(ROOT / "assets/small-icon.png", assets / "icon.png")
        for file, url in self.render.pictures.items():
            (out / url).parent.mkdir(exist_ok=True)
            # The demo films are large. A link costs nothing, and a copy is the
            # answer when the build folder is on another disk.
            try:
                os.link(ROOT / file, out / url)
            except OSError:
                shutil.copy(ROOT / file, out / url)

        kinds = {"type": 1, "enum": 1, "library": 1}
        nav = {
            ident: [[group.title, [[page.title, page.url] + ([page.kind] if page.kind in kinds else []) for page in group.pages]] for group in groups]
            for ident, _, groups in self.tabs
        }
        compact = {"separators": (",", ":"), "ensure_ascii": False}
        titles = {ident: title for ident, title, _ in self.tabs}
        (assets / "nav.js").write_text(f"window.NAV={json.dumps(nav, **compact)};window.TABS={json.dumps(titles, **compact)};\n")
        (assets / "search.js").write_text(f"window.SEARCH={json.dumps(self._search(), **compact)};\n")

        order = {ident: [page for group in groups for page in group.pages] for ident, _, groups in self.tabs if ident in ("learn", "guides")}
        for page in [home, *self.pages.values()]:
            path = out / page.url
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(self.frame(page, order.get(page.tab, [])))

    def all_problems(self) -> list[str]:
        self.render.check_anchors()
        return [*self.problems, *self.api.problems, *self.render.problems]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, help="where the site is written")
    parser.add_argument("--check", action="store_true", help="write nothing, fail on any problem")
    parser.add_argument("--examples", type=Path, help="write each example of the reference as a .luau file")
    options = parser.parse_args()

    site = Site()
    if options.examples:
        options.examples.mkdir(parents=True, exist_ok=True)
        for entry in site.api.entries.values():
            if entry.example:
                (options.examples / f"{entry.name}.luau").write_text(entry.example.strip("\n") + "\n")
        return 0
    if options.check:
        site.out = Path("/nonexistent")
        site.write_bodies()
    elif options.out:
        site.write(options.out.resolve())
    else:
        parser.error("say --out FOLDER, --check or --examples FOLDER")

    problems = site.all_problems()
    for problem in problems:
        print(problem, file=sys.stderr)
    done = f"{len(site.pages) + 1} pages, {len(site.api.entries)} reference entries"
    if problems:
        print(f"docs-site: {done}, {len(problems)} problem(s)", file=sys.stderr)
        # A gap does not stop a build: the page with the gap is still worth reading.
        return 1 if options.check else 0
    print(f"docs-site ok - {done}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
