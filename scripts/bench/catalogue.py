"""What can be measured: every demo, every function benchmark and the entries of `entries.toml`.

A demo and a suite have an id by being there. `entries.toml` only says what is
not so: tags, a demo that needs a setting, a variant of another entry, a run
with a server in it, and what is left out.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import fnmatch
import hashlib
from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parents[2]
ENTRIES = Path(__file__).with_name("entries.toml")
EXAMPLES = Path("mono.engine/examples/assets")

ID = re.compile(r"[a-z0-9]+(?:[.-][a-z0-9]+)*")
KINDS = ("demo", "server", "link", "suite")
# What an entry may say, and of which type.
KEYS = {
	"id": str, "kind": str, "scene": str, "base": str, "covers": str, "pipeline": str,
	"tags": list, "args": list, "was": list, "flags": dict, "env": dict, "seconds": int,
}
# Parts of another demo's world. They do nothing on their own.
PARTS = {"ArenaPad", "PlaygroundPad"}
PIPELINE = re.compile(r"^--.*--render-pipeline (\S+\.pipeline)", re.M)
SUITE = re.compile(r'TEST_SUITE_ID\(\s*"([^"]+)"\s*\)')


@dataclass
class Entry:
	"""One thing to measure."""

	id: str
	kind: str
	# Below the example assets for a scene, the benchmark binary for a suite.
	scene: str = ""
	# The source file of a suite.
	source: str = ""
	covers: str = ""
	pipeline: str = ""
	# How long it is measured. Zero takes the usual minute.
	seconds: int = 0
	tags: list[str] = field(default_factory=list)
	args: list[str] = field(default_factory=list)
	was: list[str] = field(default_factory=list)
	flags: dict[str, str] = field(default_factory=dict)
	env: dict[str, str] = field(default_factory=dict)

	def settings(self) -> str:
		"""What makes this run another one than a plain run of the same scene."""
		parts = [*self.args, *(f"--flag {name}={value}" for name, value in sorted(self.flags.items()))]
		parts += [f"{name}={value}" for name, value in sorted(self.env.items())]
		return " ".join([*parts, *([self.pipeline] if self.pipeline else [])])


class Broken(Exception):
	"""`entries.toml` or the demo folder says something that cannot be."""


def slug(name: str) -> str:
	return re.sub(r"[^a-z0-9.]+", "-", name.lower()).strip("-")


def find_demos(root: Path) -> list[Entry]:
	assets = root / EXAMPLES
	found = []
	for path in sorted([*(assets / "scripts").glob("*.luau"), *(assets / "worlds").glob("*.a*")]):
		if path.stem in PARTS:
			continue
		entry = Entry(f"demo.{slug(path.stem)}", "demo", scene=str(path.relative_to(assets)))
		# A demo made for a frame of its own says so in the command its header gives.
		if path.suffix == ".luau" and (frame := PIPELINE.search(path.read_text(encoding="utf-8"))):
			entry.pipeline = f"pipelines/{frame[1]}"
		found.append(entry)
	return found


def find_suites(root: Path) -> list[Entry]:
	"""Every benchmark suite by its source, so that the list needs no build."""
	found = []
	for path in sorted(root.glob("mono.*/**/benchmarks/**/*.cpp")):
		module = path.relative_to(root).parts
		module = module[: module.index("benchmarks")]
		for name in SUITE.findall(path.read_text(encoding="utf-8", errors="replace")):
			binary = f"bench_{module[-1].removeprefix('mono.')}"
			tags = ["complexsims"] if module[0] == "mono.complexsims" else []
			found.append(
				Entry(f"suite.{slug(name)}", "suite", f"{binary}:{name}", str(path.relative_to(root)), tags=tags)
			)
	return found


def load(root: Path = ROOT, entries: Path = ENTRIES) -> tuple[dict[str, Entry], dict[str, str]]:
	"""Every entry by its id, and why each skipped id is skipped. Raises `Broken` with all that is wrong."""
	wrong: list[str] = []
	known: dict[str, Entry] = {}
	for entry in [*find_demos(root), *find_suites(root)]:
		if entry.id in known:
			wrong.append(f"{entry.id}: both {known[entry.id].scene} and {entry.scene} have this id")
		known[entry.id] = entry

	try:
		file = tomllib.loads(entries.read_text(encoding="utf-8"))
	except (OSError, tomllib.TOMLDecodeError) as error:
		raise Broken(f"{entries}: {error}") from error
	wrong += [f"unknown table '{name}'" for name in file if name not in ("entry", "skip")]
	rows: dict[str, dict] = {}
	for row in file.get("entry", []):
		name = row.get("id", "")
		if not isinstance(name, str) or not ID.fullmatch(name) or name.split(".")[0] not in KINDS:
			wrong.append(f"'{name}' is no id: lower case words with dots, the first one of {', '.join(KINDS)}")
			continue
		for key, value in row.items():
			if key not in KEYS:
				wrong.append(f"{name}: unknown key '{key}'")
			elif not isinstance(value, KEYS[key]):
				wrong.append(f"{name}: '{key}' must be a {KEYS[key].__name__}")
		if name in rows:
			wrong.append(f"{name}: written down twice")
		rows[name] = row
	if wrong:
		raise Broken("\n".join(wrong))

	resolved: dict[str, Entry | None] = {}

	def resolve(name: str, through: tuple[str, ...] = ()) -> Entry | None:
		"""The entry with all it takes from its base."""
		if name in through:
			wrong.append(f"{name}: its base leads back to itself")
			return None
		if name not in resolved:
			resolved[name] = build(name, rows[name], through) if name in rows else known.get(name)
		return resolved[name]

	def build(name: str, row: dict, through: tuple[str, ...]) -> Entry | None:
		base = resolve(row["base"], (*through, name)) if "base" in row else known.get(name)
		if "base" in row and base is None:
			if not through and row["base"] not in rows:
				wrong.append(f"{name}: there is no '{row['base']}' to be its base")
			return None
		entry = Entry(name, row.get("kind", base.kind if base else name.split(".")[0]))
		if base is not None:
			entry.scene, entry.source, entry.pipeline, entry.seconds = base.scene, base.source, base.pipeline, base.seconds
			entry.args, entry.flags, entry.env = list(base.args), dict(base.flags), dict(base.env)
		entry.scene = row.get("scene", entry.scene)
		entry.pipeline = row.get("pipeline", entry.pipeline)
		entry.seconds = row.get("seconds", entry.seconds)
		if "seconds" in row and not 10 <= entry.seconds <= 60:
			wrong.append(f"{name}: 'seconds' is from 10 to 60")
		entry.args += row.get("args", [])
		entry.flags |= {key: str(value) for key, value in row.get("flags", {}).items()}
		entry.env |= {key: str(value) for key, value in row.get("env", {}).items()}
		entry.covers, entry.was = row.get("covers", ""), row.get("was", [])
		# Tags are not taken from a base: a variant is not in a set by itself.
		entry.tags = row.get("tags", [])
		return entry

	for name in rows:
		resolve(name)
	known |= {name: entry for name, entry in resolved.items() if entry is not None}
	assets = root / EXAMPLES
	for name in rows:
		entry = known.get(name)
		if entry is None:
			continue
		if entry.kind not in KINDS or entry.kind != name.split(".")[0]:
			wrong.append(f"{name}: kind '{entry.kind}' does not go with its id")
		elif entry.kind == "suite" and not entry.source:
			wrong.append(f"{name}: no benchmark has this TEST_SUITE_ID")
		elif entry.kind != "suite" and (not entry.scene or not (assets / entry.scene).is_file()):
			wrong.append(f"{name}: there is no scene '{entry.scene}'")
		elif entry.pipeline and not (assets / entry.pipeline).is_file():
			wrong.append(f"{name}: there is no pipeline '{entry.pipeline}'")

	old: dict[str, str] = {}
	for entry in known.values():
		for name in entry.was:
			if name in known or name in old:
				wrong.append(f"{entry.id}: '{name}' in `was` is in use by {name if name in known else old[name]}")
			old[name] = entry.id
	skipped: dict[str, str] = {}
	for row in file.get("skip", []):
		if set(row) != {"id", "why"} or not row["why"]:
			wrong.append(f"a skip needs an id and why, not {row}")
		elif row["id"] not in known:
			wrong.append(f"{row['id']}: skipped and not there")
		else:
			skipped[row["id"]] = row["why"]
	if wrong:
		raise Broken("\n".join(dict.fromkeys(wrong)))
	return known, skipped


def choose(known: dict[str, Entry], skipped: dict[str, str], wanted: list[str]) -> list[Entry]:
	"""The entries that ids, patterns and `@tags` name, each once and in the order asked for."""
	chosen: dict[str, Entry] = {}
	for word in wanted:
		if word in known:
			chosen[word] = known[word]
			continue
		if word.startswith("@"):
			found = [entry for entry in known.values() if word[1:] in entry.tags]
		else:
			found = [entry for entry in known.values() if fnmatch.fnmatchcase(entry.id, word)]
			found += [entry for entry in known.values() if word in entry.was]
		found = [entry for entry in found if entry.id not in skipped]
		if not found:
			near = [name for name in known if word.strip("@*") in name][:8]
			raise Broken(f"nothing is called '{word}'" + (f". Near it: {', '.join(near)}" if near else ""))
		chosen |= {entry.id: entry for entry in found}
	return list(chosen.values())


def scene_files(entry: Entry, assets: Path) -> list[Path]:
	"""The files that decide what an entry shows: its scene, its camera, its pipeline and the libraries they name."""
	scene = assets / entry.scene
	cameras = sorted((assets / "scripts/client/DemoCameras").glob(f"{scene.name.split('.')[0]}.client.*"))
	files = [scene, *cameras, *([assets / entry.pipeline] if entry.pipeline else [])]
	libraries = {path.name.split(".")[0]: path for path in sorted((assets / "scripts/libraries").glob("*"))}
	# The list grows while it is read, since a library names others.
	for path in files:
		if path.suffix not in (".luau", ".js"):
			continue
		for name in libraries.keys() & set(re.findall(r"\w+", path.read_text(encoding="utf-8", errors="replace"))):
			library = libraries.pop(name)
			files += [library] if library.is_file() else sorted(one for one in library.rglob("*") if one.is_file())
	return sorted(files)


def scene_hash(entry: Entry, assets: Path) -> str:
	"""Changes with anything the scene is made of, so that two different scenes are never compared."""
	if entry.kind == "suite":
		return hashlib.sha256((ROOT / entry.source).read_bytes()).hexdigest()[:12]
	digest = hashlib.sha256()
	for path in scene_files(entry, assets):
		digest.update(str(path.relative_to(assets)).encode() + b"\0" + path.read_bytes())
	return digest.hexdigest()[:12]
