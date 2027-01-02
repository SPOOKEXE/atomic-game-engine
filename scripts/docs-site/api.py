"""The script API as the reference pages see it.

Three files make it. `api-dump.json` has every name and its types, from the class
table and the type checker. `docs/api/properties.json` has what each class
property does and its default, from the C++ tables. `docs/api/*.toml` has what
people write: a summary for each class, enum and value type, and a sentence for
each method and event. One TOML file is one group in the sidebar.
"""

import json
import re
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

from history import History

# Rows of the type table that only help the type checker.
CHECKER_TYPES = {"CreatableInstances", "GetServiceMethod", "Services"}

DUMP = "mono.engine/script/bindings/api-dump.json"
PROPERTIES = "docs/api/properties.json"
TEXT = "docs/api"

# The tables a TOML file may hold, by the kind of page each one describes.
TABLES = {"classes": "class", "datatypes": "datatype", "enums": "enum", "libraries": "library"}
ENTRY_KEYS = {"summary", "details", "example", "guides", "members", "items"}
FILE_KEYS = {"title", "order", "summary", "globals", "types", *TABLES}

# What every signal type offers. A page for each of fifty would say the same.
SIGNAL = "Signal"


@dataclass
class Member:
    """One property, method, event, constructor, constant or function."""

    name: str
    kind: str
    data: dict
    text: str = ""
    default: str = ""
    # The release it is new in, or "".
    since: str = ""
    # The class the declarations put it on, when that is not where it works.
    declared: str = ""

    @property
    def parameters(self) -> list[dict]:
        return self.data.get("parameters", [])


@dataclass
class Entry:
    """One page of the reference."""

    name: str
    kind: str
    group: "Group | None" = None
    summary: str = ""
    details: str = ""
    example: str = ""
    guides: list[str] = field(default_factory=list)
    tags: list[str] = field(default_factory=list)
    superclass: str = ""
    retired: str = ""
    since: str = ""
    service: dict | None = None
    members: list[Member] = field(default_factory=list)
    # Enum items as (name, value, text).
    items: list[tuple[str, int, str]] = field(default_factory=list)

    @property
    def url(self) -> str:
        folder = {"class": "classes", "datatype": "datatypes", "enum": "enums", "library": "libraries"}
        return f"reference/{folder[self.kind]}/{self.name}.html"

    def of_kind(self, *kinds: str) -> list[Member]:
        return [member for member in self.members if member.kind in kinds]


@dataclass
class Group:
    """One TOML file: a title in the sidebar and the entries under it."""

    slug: str
    title: str
    order: int
    summary: str
    entries: list[Entry] = field(default_factory=list)


class Api:
    """Every entry, and what is wrong with the text about them."""

    def __init__(self, root: Path):
        self.root = root
        self.problems: list[str] = []
        self.entries: dict[tuple[str, str], Entry] = {}
        self.groups: list[Group] = []
        # Plain global functions and values: name to (data, text).
        self.globals: dict[str, tuple[dict, str]] = {}
        # Table shapes and unions that methods take and return: (row, text).
        self.types: list[tuple[dict, str]] = []
        self.signals: list[dict] = []
        # A type as the declarations spell it, to the entry that explains it.
        self.by_type: dict[str, Entry] = {}

        dump = json.loads((root / DUMP).read_text())
        self._read_dump(dump, json.loads((root / PROPERTIES).read_text())["classes"])
        self.type_names = {row["name"] for row, _ in self.types}
        self._read_text()
        self._date()
        self._link()

    # -- the generated half ----------------------------------------------------

    def _add(self, entry: Entry) -> Entry:
        self.entries[entry.kind, entry.name] = entry
        return entry

    def _read_dump(self, dump: dict, properties: dict) -> None:
        services = {service["type"]: service for service in dump["services"]}
        self.instance_members: dict[str, dict] = {}

        for data in dump["classes"]:
            name = data["name"]
            known = properties.get(name, {})
            entry = self._add(
                Entry(
                    name=name,
                    kind="class",
                    tags=list(data["tags"]),
                    superclass=data["superclass"] or "",
                    retired=known.get("retired", ""),
                    service=services.get(name),
                )
            )
            for member in data["members"]:
                # The declarations put every method a class without a type of
                # its own has on Instance. The text says whose each one is.
                if name == "Instance" and member["kind"] != "property":
                    self.instance_members[member["name"]] = member
                    continue
                about = known.get("properties", {}).get(member["name"], {})
                entry.members.append(
                    Member(
                        member["name"],
                        member["kind"],
                        member,
                        re.sub(r"^Read-only: (\w)", lambda m: m[1].upper(), about.get("description", "")),
                        about.get("default", ""),
                    )
                )
            self.by_type[name] = entry

        for data in dump["datatypes"]:
            name, tags = data["name"], data.get("tags", [])
            if SIGNAL in tags and name not in services:
                self.signals.append(data)
                continue
            # A service with no row in the class table is still a class to the
            # person who calls it, under the name `GetService` takes.
            service = services.get(name)
            entry = self._add(
                Entry(
                    name=service["name"] if service else name,
                    kind="class" if service else "datatype",
                    tags=list(tags),
                    service=service,
                )
            )
            for kind, key in (("constructor", "constructors"), ("constant", "constants"), ("operator", "operators")):
                entry.members += [Member(row["name"], kind, row) for row in data.get(key, [])]
            entry.members += [Member(row["name"], row["kind"], row) for row in data["members"]]
            self.by_type[name] = entry

        for data in dump["enums"]:
            entry = self._add(Entry(name=data["name"], kind="enum"))
            entry.items = [(item["name"], item["value"], "") for item in data["items"]]
            self.by_type[f"Enum.{data['name']}"] = entry

        for data in dump["globals"]:
            if data["kind"] == "library" and "datatype" not in data:
                # `Instance.new` belongs on the page of Instance.
                if data["name"] == "Instance":
                    rows = [Member(row["name"], "constructor", row) for row in data["functions"]]
                    for row in rows:
                        row.data = {**row.data, "parameters": [{"name": "className", "type": "string"}, *row.parameters[1:]]}
                    self.entries["class", "Instance"].members[:0] = rows
                    continue
                entry = self._add(Entry(name=data["name"], kind="library"))
                entry.members = [Member(row["name"], "function", row) for row in data["functions"]]
                entry.members += [Member(row["name"], "value", row) for row in data["values"]]
            elif data["kind"] in ("function", "value") and data["name"] not in {s["name"] for s in dump["services"]}:
                self.globals[data["name"]] = (data, "")
        self.types = [(row, "") for row in dump["types"] if row["name"] not in CHECKER_TYPES]

    # -- the written half ------------------------------------------------------

    def _read_text(self) -> None:
        type_text: dict[str, str] = {}
        for path in sorted((self.root / TEXT).glob("*.toml")):
            where = f"{TEXT}/{path.name}"
            try:
                data = tomllib.loads(path.read_text())
            except tomllib.TOMLDecodeError as error:
                self.problems.append(f"{where}: {error}")
                continue
            self._unknown(where, data, FILE_KEYS)
            group = Group(path.stem, data.get("title", path.stem), data.get("order", 99), data.get("summary", ""))
            self.groups.append(group)
            for table, kind in TABLES.items():
                for name, text in data.get(table, {}).items():
                    self._describe(f"{where}: {table}.{name}", group, kind, name, text)
            for name, text in data.get("globals", {}).items():
                if name not in self.globals:
                    self.problems.append(f"{where}: no global named {name}")
                else:
                    self.globals[name] = (self.globals[name][0], text)
            for name, text in data.get("types", {}).items():
                if name not in self.type_names:
                    self.problems.append(f"{where}: no type named {name}")
                type_text[name] = text
        self.groups.sort(key=lambda group: (group.order, group.title))
        self.types = [(row, type_text.get(row["name"], "")) for row, _ in self.types]

        for entry in self.entries.values():
            self._complete(entry)
        claimed = {member.name for entry in self.entries.values() for member in entry.members if member.declared}
        for name, member in self.instance_members.items():
            if name not in claimed:
                self.problems.append(f"Instance.{name} ({member['kind']}): no class in {TEXT} lists it as a member")
        for name, text in [(name, text) for name, (_, text) in self.globals.items()] + [(row["name"], text) for row, text in self.types]:
            if not text:
                self.problems.append(f"{name}: no text in globals or types of a file in {TEXT}")

    def _unknown(self, where: str, data: dict, allowed: set[str]) -> None:
        for key in data.keys() - allowed:
            self.problems.append(f"{where}: unknown key {key}")

    def _describe(self, where: str, group: Group, kind: str, name: str, text: dict) -> None:
        entry = self.entries.get((kind, name))
        if entry is None:
            self.problems.append(f"{where}: the engine has no such {kind}")
            return
        if entry.group is not None:
            self.problems.append(f"{where}: also described in {entry.group.slug}.toml")
            return
        self._unknown(where, text, ENTRY_KEYS)
        entry.group = group
        group.entries.append(entry)
        entry.summary = text.get("summary", "")
        entry.details = text.get("details", "")
        entry.example = text.get("example", "")
        entry.guides = text.get("guides", [])

        about = self._sentences(where, entry, dict(text.get("members", {})))
        for member in entry.members:
            if member.name not in about:
                continue
            # Studio's own classes are not in the table the C++ texts come from.
            if kind == "class" and member.kind == "property" and member.text:
                self.problems.append(f"{where}.{member.name}: a property's text is its C++ ecs::PropertyDoc")
            said = about[member.name]
            member.text = said.pop(0) if isinstance(said, list) else said
        for extra in about.keys() - {member.name for member in entry.members}:
            shared = self.instance_members.get(extra)
            if kind != "class" or shared is None:
                self.problems.append(f"{where}: no member named {extra}")
                continue
            declared = "" if name == "Instance" else "Instance"
            member = Member(extra, shared["kind"], shared, about[extra], declared=declared or "Instance")
            entry.members.append(member)
        items = dict(text.get("items", {}))
        entry.items = [(item, value, items.pop(item, "")) for item, value, _ in entry.items]
        for extra in items:
            self.problems.append(f"{where}: no item named {extra}")

    def _sentences(self, where: str, entry: Entry, about: dict) -> dict:
        """The text of each member: one string, or a list with one for each overload."""
        for name, said in list(about.items()):
            overloads = sum(member.name == name for member in entry.members)
            if isinstance(said, list) and all(isinstance(row, str) for row in said) and len(said) == overloads:
                about[name] = list(said)
            elif not isinstance(said, str):
                self.problems.append(f"{where}.{name}: wants a string, or a list of {overloads}, one for each overload")
                del about[name]
        return about

    def _date(self) -> None:
        """Marks what is new in a release. The members of a new entry are not marked again."""
        self.history = History(self.root, DUMP)
        for entry in self.entries.values():
            entry.since = self.history.since(entry.kind, entry.name)
            for member in entry.members:
                owner = ("class", "Instance") if member.declared else (entry.kind, entry.name)
                since = self.history.since(*owner, member.name)
                member.since = since if since != entry.since else ""

    def _complete(self, entry: Entry) -> None:
        """Every entry is described, and so is all of it a script can call."""
        where = f"{entry.kind} {entry.name}"
        if entry.group is None:
            self.problems.append(f"{where}: no file in {TEXT} describes it")
            return
        if not entry.summary:
            self.problems.append(f"{where}: no summary")
        for member in entry.members:
            if not member.text and member.kind != "operator":
                self.problems.append(f"{where}.{member.name} ({member.kind}): no text")

    # -- what points at what ---------------------------------------------------

    def _link(self) -> None:
        self.children: dict[str, list[str]] = {}
        for entry in self.entries.values():
            if entry.superclass:
                self.children.setdefault(entry.superclass, []).append(entry.name)

        # Which members take or return each type.
        self.uses: dict[tuple[str, str], list[tuple[Entry, Member]]] = {}
        self.type_uses: dict[str, list[tuple[Entry, Member]]] = {}
        for entry in self.entries.values():
            for member in entry.members:
                spelled = " ".join(
                    [member.data.get("type", ""), str(member.data.get("returns", ""))]
                    + [parameter["type"] for shape in (member.data, *member.data.get("overloads", [])) for parameter in shape.get("parameters", [])]
                )
                for word in set(re.findall(r"Enum\.\w+|\w+", spelled)):
                    target = self.by_type.get(word)
                    if target is not None and target is not entry:
                        self.uses.setdefault((target.kind, target.name), []).append((entry, member))
                    elif word in self.type_names:
                        self.type_uses.setdefault(word, []).append((entry, member))

    def ancestry(self, entry: Entry) -> list[Entry]:
        """The classes an entry inherits from, nearest first."""
        found = []
        while entry.superclass:
            entry = self.entries["class", entry.superclass]
            found.append(entry)
        return found

    def find(self, word: str) -> Entry | None:
        """The entry a word in running text names, if it names one."""
        for kind in ("class", "datatype", "library"):
            if (kind, word) in self.entries:
                return self.entries[kind, word]
        return self.by_type.get(word)
