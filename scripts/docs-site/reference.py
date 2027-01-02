"""The reference pages: one for each class, value type, enum and library."""

import html
import json
import re

from api import Api, Entry, Member
from history import NEXT
from markdown import Renderer

E = html.escape
MANIFEST = "mono.engine/script/bindings/manifest.json"

# What a tag of the dump means to the person who reads the page.
TAGS = {
    "NotCreatable": ("Not creatable", "`Instance.new` refuses this class."),
    "NotBrowsable": ("Not browsable", "Studio does not offer it for insertion."),
    "Service": ("Service", "One of each world. Get it with `game:GetService`."),
    "Abstract": ("Abstract", "Only classes that inherit from it have instances."),
    "PluginSecurity": ("Plugin only", "Only a Studio plugin can use it."),
    "RuntimeLocal": ("Viewer only", "Each client has its own. It never replicates."),
    "Deprecated": ("Deprecated", "Kept for old files and scripts."),
    "DeclarationOnly": ("Type only", "Named by the declarations. No instance reports it as its class."),
}
SECTIONS = (
    ("constructor", "Constructors"),
    ("constant", "Constants"),
    ("property", "Properties"),
    ("method", "Methods"),
    ("event", "Events"),
    ("function", "Functions"),
    ("value", "Values"),
    ("operator", "Operators"),
)
OPERATORS = {"__add": "+", "__sub": "-", "__mul": "*", "__div": "/", "__idiv": "//", "__mod": "%", "__pow": "^", "__eq": "==", "__lt": "<", "__le": "<=", "__concat": ".."}
KIND_WORD = {"class": "class", "datatype": "type", "enum": "enum", "library": "library"}


def split_fields(spelled: str) -> list[str] | None:
    """The rows of a `{ name: type, ... }` type, or None for any other type."""
    spelled = spelled.strip()
    if not re.match(r"\{\s*\w+: ", spelled) or not spelled.endswith("}"):
        return None
    rows, depth, start = [], 0, 1
    for index, char in enumerate(spelled):
        if char in "{(":
            depth += 1
        elif char in "})":
            depth -= 1
        elif char == "," and depth == 1:
            rows.append(spelled[start:index].strip())
            start = index + 1
    rows.append(spelled[start:-1].strip())
    return [row for row in rows if row]


class Reference:
    def __init__(self, api: Api, render: Renderer):
        self.api, self.render = api, render
        manifest = json.loads((api.root / MANIFEST).read_text())
        # What each property is stored in, for people who also use components.
        self.stored = {
            (row["name"], prop["name"]): prop["reads"] for row in manifest["classes"] for prop in row["properties"]
        }

    # -- pieces ----------------------------------------------------------------

    def link(self, entry: Entry, page: str, member: str = "") -> str:
        anchor = f"#{member}" if member else ""
        return f'<a href="{Renderer.relative(entry.url + anchor, page)}">{E(member or entry.name)}</a>'

    def words(self, text: str, entry: Entry) -> str:
        return self.render.inline(text, f"docs/api/{entry.group.slug}.toml" if entry.group else "docs/api", entry.url)

    def signature(self, entry: Entry, member: Member, page: str, data: dict | None = None) -> str:
        data = data or member.data
        spell = lambda spelled: self.render.type_html(" ".join(spelled.split()), page)
        if member.kind == "operator":
            symbol = OPERATORS.get(member.name)
            if member.name == "__unm":
                left = f"-{E(entry.name)}"
            elif symbol and member.parameters:
                left = f"{E(entry.name)} {E(symbol)} {spell(member.parameters[0]['type'])}"
            else:
                left = f"{E(member.name)}({E(entry.name)})"
            return f"{left}: {spell(data['returns'])}"
        joint = ":" if member.kind == "method" else "."
        name = f'<span class="owner">{E(entry.name)}{joint}</span><b>{E(member.name)}</b>'
        if member.kind in ("property", "constant", "value"):
            rows = split_fields(data["type"])
            if rows:
                return name + ": {\n" + "".join(f"  {spell(row)},\n" for row in rows) + "}"
            return f"{name}: {spell(data['type'])}"
        rows = [f"{E(row['name'])}: {spell(row['type'])}" for row in data.get("parameters", [])]
        plain = sum(len(row["name"]) + len(row["type"]) + 4 for row in data.get("parameters", []))
        arguments = "(\n  " + ",\n  ".join(rows) + "\n)" if plain > 74 else f"({', '.join(rows)})"
        returns = data.get("returns")
        tail = f": {spell(returns)}" if returns and returns != "()" else ""
        return name + arguments + tail

    def brief(self, entry: Entry, member: Member, page: str, shown: Entry | None = None) -> str:
        """One row of a summary table."""
        spell = lambda spelled: self.render.type_html(spelled, page)
        if member.kind in ("property", "constant", "value"):
            kind = member.data["type"]
            tail = ": " + ("table" if split_fields(kind) else spell(kind))
        else:
            names = ", ".join(row["name"] for row in member.parameters)
            returns = member.data.get("returns")
            tail = f"({E(names)})" + (f": {spell(returns)}" if returns and returns != "()" and len(returns) < 48 else "")
        text = re.split(r"(?<=[.!?])\s", member.text, maxsplit=1)[0]
        return (
            f'<tr><td class="name"><a href="#{E(member.name)}">{E(member.name)}</a><span class="type">{tail}</span></td>'
            f"<td>{self.words(text, entry) if text else ''}</td></tr>"
        )

    def default(self, entry: Entry, member: Member, page: str) -> str:
        if not member.default or len(member.default) > 60:
            return ""
        kind = member.data["type"]
        if kind.startswith("Enum."):
            target = self.api.entries.get(("enum", kind[5:]))
            if target:
                return f'<a href="{Renderer.relative(target.url + "#" + member.default, page)}">{E(member.default)}</a>'
        shown = f'"{member.default}"' if kind == "string" else member.default
        return f"<code>{E(shown)}</code>"

    def member(self, entry: Entry, member: Member, rows: list[Member], page: str) -> str:
        """The full text of one member; `rows` are its overloads."""
        facts = [f"New in {E(member.since)}"] if member.since else []
        if member.kind == "property":
            if not member.data.get("writable", True):
                facts.append("Read only")
            default = self.default(entry, member, page)
            if default:
                facts.append(f"Default {default}")
            stored = self.stored.get((entry.name, member.name))
            if stored:
                components = Renderer.relative(self.render.urls["docs/engine/ECS_COMPONENTS.md"], page)
                facts.append("Component " + ", ".join(f'<a href="{components}#{name}"><code>{name}</code></a>' for name in stored[:2]))
        source = f"docs/api/{entry.group.slug}.toml" if entry.group else "docs/api"
        shapes: list[tuple[list[str], str]] = []
        for row in rows:
            shown = [self.signature(entry, row, page)]
            shown += [self.signature(entry, row, page, data) for data in row.data.get("overloads", [])]
            # Overloads that share a text stand together above it.
            if shapes and shapes[-1][1] == row.text:
                shapes[-1][0].extend(shown)
            else:
                shapes.append((shown, row.text))
        body = "".join(
            f'<pre class="signature">{chr(10).join(shown)}</pre>' + (self.render.text(text, source, page)[0] if text else "")
            for shown, text in shapes
        )
        return (
            f'<section class="member" id="{E(member.name)}">'
            f'<h4><a href="#{E(member.name)}">{E(member.name)}</a>'
            + "".join(f'<span class="fact">{fact}</span>' for fact in facts)
            + f"</h4>{body}</section>\n"
        )

    # -- pages -----------------------------------------------------------------

    def page(self, entry: Entry) -> tuple[str, list[tuple[int, str, str]]]:
        """The body of an entry's page and its headings."""
        out: list[str] = []
        headings: list[tuple[int, str, str]] = []
        page = entry.url
        parents = self.api.ancestry(entry) if entry.kind == "class" else []

        tags = [TAGS.get(tag, (tag, "")) for tag in entry.tags]
        if entry.service and "Service" not in entry.tags:
            tags.append(TAGS["Service"])
        out.append(
            f'<h1>{E(entry.name)}<span class="kind">{KIND_WORD[entry.kind]}</span>'
            + "".join(f'<span class="fact" title="{E(note.replace("`", ""))}">{E(word)}</span>' for word, note in tags)
            + "</h1>\n"
        )
        if parents:
            chain = [self.link(parent, page) for parent in reversed(parents)] + [E(entry.name)]
            out.append(f'<p class="chain">{" / ".join(chain)}</p>\n')
        if entry.retired:
            out.append(f'<p class="note">{self.words(entry.retired, entry)}</p>\n')
        out.append(f'<p class="lead">{self.words(entry.summary, entry)}</p>\n')

        rows = self._facts(entry, page)
        if rows:
            out.append('<table class="facts">' + "".join(f"<tr><th>{name}</th><td>{value}</td></tr>" for name, value in rows) + "</table>\n")
        source = f"docs/api/{entry.group.slug}.toml" if entry.group else "docs/api"
        if entry.details:
            out.append(self.render.text(entry.details, source, page)[0])
        if entry.example:
            headings.append((2, "example", "Example"))
            out.append('<h2 id="example">Example</h2>\n' + self.render.code(entry.example.strip("\n"), "luau", page))

        if entry.kind == "enum":
            self._items(entry, out, headings)
        else:
            self._members(entry, parents, out, headings)
        self._uses(entry, out, headings)
        self.render.anchors[page] = {anchor for _, anchor, _ in headings} | {m.name for m in entry.members} | {i[0] for i in entry.items}
        return "".join(out), headings

    def _facts(self, entry: Entry, page: str) -> list[tuple[str, str]]:
        rows = []
        if entry.kind == "class":
            children = sorted(self.api.children.get(entry.name, []))
            if entry.service and entry.service["availability"] == "always":
                rows.append(("Get it", f'<code>game:GetService("{E(entry.name)}")</code>'))
            elif not entry.tags or set(entry.tags) <= {"NotBrowsable", "Deprecated"}:
                rows.append(("Create", f'<code>Instance.new("{E(entry.name)}")</code>'))
            if children:
                links = ", ".join(self.link(self.api.entries["class", name], page) for name in children)
                rows.append(("Inherited by", links))
            if entry.service and entry.service["availability"] != "always":
                rows.append(("Where", "Studio only"))
            if entry.service and entry.service["languages"] == ["luau"]:
                rows.append(("Language", "Luau only"))
        if entry.since:
            rows.append(("New in", E(entry.since)))
        guides = []
        for file in entry.guides:
            url = self.render.urls.get(file)
            if url not in self.titles:
                self.render.problems.append(f"docs/api: {entry.name} names the guide {file}, which is not a page")
                continue
            guides.append(url)
        seen = self.render.mentions.get(page, {})
        for url, count in sorted(seen.items(), key=lambda row: (-row[1], row[0])):
            if url.startswith(("learn/", "guides/")) and url not in guides and len(guides) < 6 and count > 1:
                guides.append(url)
        if guides:
            links = ", ".join(f'<a href="{Renderer.relative(url, page)}">{E(self.titles[url])}</a>' for url in guides)
            rows.append(("Guides", links))
        return rows

    def _members(self, entry: Entry, parents: list[Entry], out: list[str], headings: list) -> None:
        page = entry.url
        kinds = []
        for kind, title in SECTIONS:
            grouped: dict[str, list[Member]] = {}
            for member in sorted(entry.of_kind(kind), key=lambda row: row.name.lower()):
                grouped.setdefault(member.name, []).append(member)
            if grouped:
                kinds.append((kind, title, grouped))

        if kinds:
            headings.append((2, "summary", "Summary"))
            out.append('<h2 id="summary">Summary</h2>\n')
        for kind, title, grouped in kinds:
            if kind == "operator":
                continue
            out.append(f'<h3 class="count">{title}<span>{len(grouped)}</span></h3><table class="summary">')
            out += [self.brief(entry, rows[0], page) for rows in grouped.values()]
            out.append("</table>\n")

        inherited = [(parent, [member for member in parent.members if member.kind != "constructor"]) for parent in parents]
        inherited = [(parent, rows) for parent, rows in inherited if rows]
        if inherited:
            if not kinds:
                headings.append((2, "summary", "Summary"))
                out.append('<h2 id="summary">Summary</h2>\n')
            out.append('<h3 class="count">Inherited members</h3>\n')
            for parent, rows in inherited:
                links = "".join(f"<li>{self.link(parent, page, name)}</li>" for name in sorted({row.name for row in rows}, key=str.lower))
                out.append(
                    f'<details class="inherited"><summary>{len({row.name for row in rows})} from {E(parent.name)}</summary>'
                    f'<ul class="names">{links}</ul></details>\n'
                )
        for kind, title, grouped in kinds:
            anchor = title.lower()
            headings.append((2, anchor, title))
            out.append(f'<h2 id="{anchor}">{title}</h2>\n')
            if kind == "operator":
                rows = [self.signature(entry, member, page) for group in grouped.values() for member in group]
                out.append(f'<pre class="signature">{chr(10).join(rows)}</pre>\n')
                continue
            for name, rows in grouped.items():
                headings.append((3, name, name))
                out.append(self.member(entry, rows[0], rows, page))

    def _items(self, entry: Entry, out: list[str], headings: list) -> None:
        headings.append((2, "items", "Items"))
        described = any(text for _, _, text in entry.items)
        out.append('<h2 id="items">Items</h2>\n<table class="summary items"><tr><th>Name</th><th>Value</th>' + ("<th>Meaning</th>" if described else "") + "</tr>")
        for name, value, text in entry.items:
            meaning = f"<td>{self.words(text, entry) if text else ''}</td>" if described else ""
            out.append(f'<tr id="{E(name)}"><td class="name"><a href="#{E(name)}">{E(name)}</a></td><td class="number">{value}</td>{meaning}</tr>')
        out.append("</table>\n")

    def _uses(self, entry: Entry, out: list[str], headings: list) -> None:
        uses = self.api.uses.get((entry.kind, entry.name), [])
        if entry.kind == "class" and entry.name in ("Instance",) or not uses:
            return
        headings.append((2, "used-by", "Used by"))
        links = sorted({(owner.name, member.name, owner.url) for owner, member in uses})
        rows = "".join(
            f'<li><a href="{Renderer.relative(url + "#" + member, entry.url)}">{E(owner)}.{E(member)}</a></li>' for owner, member, url in links
        )
        out.append(f'<h2 id="used-by">Used by</h2>\n<ul class="names">{rows}</ul>\n')

    # -- lists -----------------------------------------------------------------

    def index(self, page: str, kinds: tuple[str, ...], title: str, lead: str) -> tuple[str, list]:
        """Every entry of some kinds, under its group, with its summary."""
        headings, out = [], [f"<h1>{title}</h1>\n<p class=\"lead\">{lead}</p>\n"]
        for group in self.api.groups:
            rows = sorted((entry for entry in group.entries if entry.kind in kinds), key=lambda row: row.name)
            if not rows:
                continue
            headings.append((2, group.slug, group.title))
            out.append(f'<h2 id="{group.slug}">{E(group.title)}</h2>\n<table class="summary">')
            for entry in rows:
                text = self.render.inline(entry.summary, f"docs/api/{group.slug}.toml", page)
                since = f' <span class="fact">New in {E(entry.since)}</span>' if entry.since == NEXT else ""
                out.append(f'<tr><td class="name">{self.link(entry, page)}</td><td>{text}{since}</td></tr>')
            out.append("</table>\n")
        return "".join(out), headings

    def changes(self, page: str) -> tuple[str, list]:
        """What each release added to the script API and took away, newest first."""
        history = self.api.history
        out = [
            "<h1>Changes by release</h1>\n<p class=\"lead\">What each release added to the script API and took away. "
            "It compares the API lists of the release tags, so it has names and not behavior. "
            + (f"It starts after {E(history.oldest)}." if history.oldest else "This copy was built from a clone without release tags, so it is empty.")
            + "</p>\n"
        ]
        headings = []
        for release, added, removed in history.releases:
            anchor = release.replace(" ", "-").replace(".", "-")
            title = "Next release" if release == NEXT else release
            headings.append((2, anchor, title))
            out.append(f'<h2 id="{anchor}">{E(title)}</h2>\n')
            fresh = {(kind, name) for kind, name, member in added if not member}
            for kinds, word in ((("class",), "New classes and services"), (("datatype", "library"), "New value types and libraries"), (("enum",), "New enums")):
                rows = sorted((name, kind) for kind, name in fresh if kind in kinds)
                # A name that a later release removed has no page.
                links = [self.link(entry, page) if (entry := self.api.entries.get((kind, name))) else E(name) for name, kind in rows]
                if links and kinds == ("enum",):
                    items = [", ".join(E(item) for item, _, _ in entry.items) if (entry := self.api.entries.get((kind, name))) else "" for name, kind in rows]
                    out.append(f'<h3 class="count">{word}<span>{len(links)}</span></h3><table class="summary">' + "".join(f'<tr><td class="name">{link}</td><td>{text}</td></tr>' for link, text in zip(links, items)) + "</table>\n")
                elif links:
                    out.append(f'<h3 class="count">{word}<span>{len(links)}</span></h3><ul class="names">' + "".join(f"<li>{each}</li>" for each in links) + "</ul>\n")
            for rows, word, gone in ((added, "New on what was there", False), (removed, "Removed", True)):
                owners: dict[tuple[str, str], list[str]] = {}
                whole = {(kind, name) for kind, name, member in rows if not member}
                for kind, name, member in sorted(rows, key=lambda row: (row[1].lower(), row[2].lower())):
                    if (kind, name) in whole and member:
                        continue
                    owners.setdefault((kind, name), []).append(member)
                if gone:
                    lines = [(E(name), "The whole " + KIND_WORD[kind] if members == [""] else ", ".join(E(member) for member in members)) for (kind, name), members in owners.items()]
                else:
                    lines = self._added(owners, fresh, page)
                if lines:
                    out.append(f'<h3 class="count">{word}</h3><table class="summary">' + "".join(f'<tr><td class="name">{name}</td><td>{text}</td></tr>' for name, text in lines) + "</table>\n")
        return "".join(out), headings

    def _added(self, owners: dict[tuple[str, str], list[str]], fresh: set, page: str) -> list[tuple[str, str]]:
        """New members beside the class each one works on, which the dump does not know."""
        homes = {member.name: entry for entry in self.api.entries.values() for member in entry.members if member.declared}
        lines: dict[tuple[str, str], list[str]] = {}
        for (kind, name), members in owners.items():
            for member in members:
                home = homes.get(member) if name == "Instance" else None
                key = (home.kind, home.name) if home else (kind, name)
                if key not in fresh:
                    lines.setdefault(key, []).append(member)
        shown = []
        for key in sorted(lines, key=lambda row: row[1].lower()):
            entry = self.api.entries.get(key)
            has = {member.name for member in entry.members} | {item[0] for item in entry.items} if entry else set()
            shown.append((
                self.link(entry, page) if entry else E(key[1]),
                ", ".join(self.link(entry, page, member) if member in has else E(member) for member in lines[key]),
            ))
        return shown

    def globals(self, page: str) -> tuple[str, list]:
        out = ["<h1>Globals</h1>\n<p class=\"lead\">Names every script has without a <code>require</code>. Services are globals too, and each has a page of its own.</p>\n"]
        headings = []
        for name, (data, text) in sorted(self.api.globals.items(), key=lambda row: row[0].lower()):
            headings.append((2, name, name))
            shapes = data.get("overloads") or [data]
            holder = Entry(name=name, kind="library")
            signatures = []
            for shape in shapes:
                if data["kind"] == "function":
                    member = Member(name, "function", shape)
                    signatures.append(self.signature(holder, member, page).replace(f'<span class="owner">{E(name)}.</span>', ""))
                else:
                    signatures.append(f"<b>{E(name)}</b>: {self.render.type_html(data['type'], page)}")
            body = self.render.text(text, "docs/api/core.toml", page)[0] if text else ""
            out.append(f'<section class="member" id="{E(name)}"><h4><a href="#{E(name)}">{E(name)}</a></h4><pre class="signature">{chr(10).join(signatures)}</pre>{body}</section>\n')
        return "".join(out), headings

    def types(self, page: str) -> tuple[str, list]:
        out = ["<h1>Types</h1>\n<p class=\"lead\">Tables and unions that methods take and return. A strict script can name each one in a type annotation.</p>\n"]
        headings = []
        for data, text in sorted(self.api.types, key=lambda row: row[0]["name"].lower()):
            name = data["name"]
            headings.append((2, name, name))
            spell = lambda spelled: self.render.type_html(" ".join(spelled.split()), page)
            if "fields" in data:
                rows = "".join(f"  {E(row['name'])}: {spell(row['type'])},\n" for row in data["fields"])
                shape = f"{{\n{rows}}}"
            else:
                shape = spell(data["type"])
            body = f"<p>{self.render.inline(text, 'docs/api', page)}</p>" if text else ""
            uses = sorted({(owner.name, member.name, owner.url) for owner, member in self.api.type_uses.get(name, [])})
            links = ", ".join(f'<a href="{Renderer.relative(f"{url}#{member}", page)}">{E(owner)}.{E(member)}</a>' for owner, member, url in uses[:8])
            if links:
                body += f'<p class="used">Used by {links}{f" and {len(uses) - 8} more" if len(uses) > 8 else ""}</p>'
            out.append(f'<section class="member" id="{E(name)}"><h4><a href="#{E(name)}">{E(name)}</a></h4>{body}<pre class="signature">type <b>{E(name)}</b> = {shape}</pre></section>\n')
        return "".join(out), headings

    def signals(self, page: str) -> tuple[str, list]:
        out = [
            "<h1>Signals</h1>\n<p class=\"lead\">What an event is. Every signal has <code>Connect</code> and <code>Once</code>, which return a "
            + self.link(self.api.entries["datatype", "RBXScriptConnection"], page)
            + ". The table gives what each signal hands to the function you connect.</p>\n"
            + self.render.code("local connection = part.Touched:Connect(function(other)\n\tprint(other.Name)\nend)\n\nconnection:Disconnect()", "luau", page)
            + '<table class="summary"><tr><th>Signal</th><th>Function it calls</th><th>Other methods</th></tr>'
        ]
        for data in sorted(self.api.signals, key=lambda row: row["name"]):
            methods = {row["name"]: row for row in data["members"] if row["kind"] == "method"}
            handler = (methods.get("Connect") or {"parameters": [{"type": ""}]})["parameters"][0]["type"]
            others = ", ".join(name for name in methods if name not in ("Connect", "Once"))
            out.append(f'<tr id="{E(data["name"])}"><td class="name">{E(data["name"])}</td><td><code>{self.render.type_html(handler, page)}</code></td><td>{E(others)}</td></tr>')
        out.append("</table>\n")
        return "".join(out), []
