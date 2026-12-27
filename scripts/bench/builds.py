"""Builds the programs that are measured and keeps copies, so that a later build can be compared with them."""

from __future__ import annotations

from dataclasses import asdict, dataclass
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

from catalogue import ROOT, Broken

# Optimised as a release is, with the allocator hooks a report needs and the benchmark binaries.
# `use` takes another one.
PRESET = "bench"
TREE = ROOT / ".cache/build" / PRESET
# Unnamed builds that are kept. A build with a name stays until it is deleted by hand.
UNNAMED_KEPT = 3
PROGRAMS = ("client", "server")


@dataclass
class Build:
	"""One set of programs."""

	folder: Path
	name: str
	revision: str
	dirty: bool
	# Hash of the client and the server together.
	program: str
	named: bool = False
	kept: str = ""
	preset: str = "bench"

	def said(self) -> str:
		preset = "" if self.preset == "bench" else f"{self.preset}, "
		return f"{self.name} ({preset}{self.revision}{' with changes' if self.dirty else ''}, program {self.program})"


def use(preset: str) -> None:
	"""Builds and measures with another CMake preset from here on."""
	global PRESET, TREE
	PRESET, TREE = preset, ROOT / ".cache/build" / preset


def git(*arguments: str) -> str:
	return subprocess.run(["git", *arguments], cwd=ROOT, capture_output=True, text=True).stdout.strip()


def make(targets: list[str]) -> None:
	"""Configures and builds at low priority. The preset is configured each time, because a tree
	may have been left with other settings than its preset names."""
	jobs = os.environ.get("BUILD_JOBS", "4")
	for command in (
		["cmake", "--preset", PRESET],
		["cmake", "--build", "--preset", PRESET, "-j", jobs, "--target", *targets],
	):
		done = subprocess.run(["nice", "-n", "19", *command], cwd=ROOT, capture_output=True, text=True, errors="replace")
		if done.returncode != 0:
			raise Broken(f"{' '.join(command)} failed:\n{(done.stdout + done.stderr)[-3000:]}")


def digest(paths: list[Path]) -> str:
	found = hashlib.sha256()
	for path in paths:
		with path.open("rb") as file:
			found.update(hashlib.file_digest(file, "sha256").digest())
	return found.hexdigest()[:12]


def suites() -> Build:
	"""The benchmark binaries, which are run where they were built."""
	return Build(TREE, git("describe", "--always"), git("rev-parse", "--short=9", "HEAD"), is_dirty(), "", preset=PRESET)


def is_dirty() -> bool:
	return bool(git("status", "--porcelain", "--untracked-files=no"))


def load(store: Path) -> list[Build]:
	"""Every kept build, oldest first."""
	found = []
	for path in store.glob("*/build.json"):
		try:
			found.append(Build(path.parent, **json.loads(path.read_text(encoding="utf-8"))))
		except (OSError, TypeError, json.JSONDecodeError):
			continue
	return sorted(found, key=lambda one: one.kept)


def keep(store: Path, name: str = "") -> Build:
	"""Copies the programs that were just built, unless the same ones are there, and drops the oldest unnamed copies.

	A run uses the copy, so that a build in another window cannot change the program under it.
	"""
	program = digest([TREE / one / one for one in PROGRAMS])
	revision, dirty = git("rev-parse", "--short=9", "HEAD"), is_dirty()
	name = name or ("" if dirty else git("describe", "--exact-match", "--tags"))
	builds = load(store)
	if name and any(one.name == name and one.program != program for one in builds):
		raise Broken(f"another build is kept as '{name}'. Delete {store / name} first, or take another name")
	for one in builds:
		if one.program == program and one.name == (name or one.name):
			# The scenes may have been edited since, with no change to a program.
			copy_scenes(one.folder)
			return one
	kept = datetime.datetime.now(datetime.UTC).isoformat()
	build = Build(store / (name or program), name or program, revision, dirty, program, bool(name), kept, PRESET)
	partial = store / f".{build.name}.partial"
	shutil.rmtree(partial, ignore_errors=True)
	partial.mkdir(parents=True)
	for one in PROGRAMS:
		# A copy that shares its blocks costs nothing where the file system can do it.
		subprocess.run(["cp", "-a", "--reflink=auto", str(TREE / one), str(partial / one)], check=True)
		# Two thirds of a program are for a debugger. Its names stay, for a profiler.
		subprocess.run(["strip", "--strip-debug", str(partial / one / one)], stderr=subprocess.DEVNULL)
	copy_scenes(partial)
	about = {key: value for key, value in asdict(build).items() if key != "folder"}
	(partial / "build.json").write_text(json.dumps(about, indent=1) + "\n", encoding="utf-8")
	partial.rename(build.folder)
	unnamed = [one for one in load(store) if not one.named]
	for old in unnamed[: max(0, len(unnamed) - UNNAMED_KEPT)]:
		shutil.rmtree(old.folder)
	return build


def copy_scenes(folder: Path) -> None:
	subprocess.run(["mkdir", "-p", str(folder / "assets")], check=True)
	subprocess.run(
		["cp", "-a", "--reflink=auto", "--update=older", f"{TREE / 'assets'}/.", str(folder / "assets")], check=True
	)


def find(store: Path, word: str, now: Build) -> Build:
	"""The kept build that a word names: `self`, a name, or anything git can turn into a revision."""
	if word == "self":
		return now
	builds = load(store)
	for one in reversed(builds):
		if word in (one.name, one.program):
			return one
	revision = git("rev-parse", "--verify", "--quiet", "--short=9", f"{word}^{{commit}}")
	for one in reversed(builds):
		if revision and one.revision == revision and not one.dirty:
			return one
	there = "\n".join(f"  {one.said()}, kept {one.kept}" for one in builds) or "  none"
	raise Broken(f"no build is kept for '{word}'. Kept are:\n{there}")
