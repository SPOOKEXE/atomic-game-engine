#!/usr/bin/env python3
"""Measures demos, servers, links and functions by id, keeps every result and compares builds.

    just bench                              the ids, the tags and the last result of each. Runs nothing
    just bench demo.terrain                 one entry, 'demo.wormhole*' for a pattern, @core for a tag
    just bench @affected                    the function benchmarks that the changes reach
    just bench @core --against v0.29.0      in turns with a build that was kept
    just bench demo.cloth --against self    the same build twice, which says how much is noise
    just bench --page                       the whole history as one HTML file
    just bench --keep NAME                  keeps this build for later comparisons

Every run of a program is one measured minute, 30 seconds for the big worlds,
after ten seconds that are left out, with no window, at 2560x1440 and at most 240 frames a second. It is a
report about this machine and fails nothing: `--strict` returns 1 for a changed
count. The times of a run are void when another program used the card or the
processors meanwhile, and only its counts hold. It is tried once more when that
program had gone by the end.

A set that was stopped goes on where it was: what this very build already did
is left out, `--again` measures it anew.

`--a COMMAND --b COMMAND` runs any two commands in turns instead, see
`scripts/bench/commands.py`.
"""

from __future__ import annotations

import argparse
import contextlib
import datetime
import fcntl
import hashlib
from pathlib import Path
import re
import subprocess
import sys

import builds
import catalogue
from catalogue import ROOT, Broken, Entry
import commands
import machine
import page
import results
from results import History
import runs

STORE = ROOT / ".cache/bench"
HISTORY = STORE / "history.jsonl"
BUILDS = STORE / "builds"
# Below this rate a demo is a finding. Two frames under the cap are the cap's own jitter.
LINE = runs.RATE - 2
TRIES = 2


# --- one run ------------------------------------------------------------------


def content_of(folder: Path) -> str:
	"""Which published content a client drew from. Two machines, or two days, can differ in it."""
	log = folder / "client.log"
	text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
	found = re.search(r"content: \d+ source\(s\), first is 'dir:([^']+)'", text)
	manifests = sorted(Path(found[1]).glob("manifest.*")) if found else []
	return hashlib.sha256(b"".join(path.read_bytes() for path in manifests)).hexdigest()[:12] if manifests else "none"


def settings_of(entry: Entry) -> str:
	if entry.kind == "suite":
		return f"{runs.SAMPLES_BEFORE}+{runs.SAMPLES} samples {entry.settings()}".strip()
	size = "" if entry.kind == "server" else f"{runs.WIDTH}x{runs.HEIGHT} cap {runs.RATE} "
	return f"{size}{runs.WARMUP}+{runs.measured(entry)} s {entry.settings()}".strip()


class Session:
	"""What stays the same while a set is measured."""

	def __init__(self, history: History, signatures: dict[str, str]) -> None:
		self.history = history
		self.machine = machine.describe()
		self.signatures = signatures

	def about(self, entry: Entry, build: builds.Build) -> dict[str, object]:
		"""What a run is a run of, before there is a result."""
		program = build.program
		if entry.kind == "suite":
			program = builds.digest([build.folder / "bench" / entry.scene.split(":")[0]])
		return {
			"id": entry.id, "preset": build.preset, "program": program, "build": build.name, "revision": build.revision, "dirty": build.dirty,
			"scene": catalogue.scene_hash(entry, build.folder / "assets/examples"), "settings": settings_of(entry),
			"machine": self.machine, "signature": signature_of(entry, self.signatures),
		}

	def done(self, entry: Entry, build: builds.Build) -> dict | None:
		"""The last good run of the same thing by the same program."""
		about = self.about(entry, build)
		same = ("program", "scene", "settings")
		return next((
			row for row in reversed(self.history.good(entry.id))
			if not row["void"] and all(row[name] == about[name] for name in same) and row["machine"]["key"] == self.machine["key"]
		), None)

	def measure(self, entry: Entry, build: builds.Build, **extra: object) -> dict:
		"""Runs an entry, once more when a disturbance has passed, and stores what came of it."""
		row: dict[str, object] = {}
		for _ in range(TRIES):
			row = {
				**self.about(entry, build), "at": datetime.datetime.now(datetime.UTC).isoformat(timespec="milliseconds"),
				"content": "none", "values": {}, "notes": {}, "machine_state": {"users": {}}, "void": "", "failed": "", **extra,
			}
			folder = STORE / "last" / entry.id
			try:
				found = runs.run(entry, build.folder, folder)
				row |= {"values": found["values"], "notes": found["notes"], "machine_state": found["machine"]}
				row["void"] = machine.void_reason(found["machine"])
			except runs.Failed as error:
				row["failed"] = str(error)
			row["content"] = content_of(folder)
			self.history.add(row)
			if not row["void"] or row["machine_state"]["void_at_end"]:
				break
		return row


def said(row: dict) -> str:
	if row["failed"]:
		return f"FAILED: {row['failed']}"
	values = row["values"]
	if "fps" in values:
		text = f"{values['fps']:.1f} fps, CPU {values['cpu_ms_p50']:.2f} ms, GPU {values.get('gpu_ms_p50', 0.0):.2f} ms"
	elif "tick_ms_p50" in values:
		text = f"tick {values['tick_ms_p50']:.2f} ms, 99 % below {values['tick_ms_p99']:.2f} ms"
	else:
		text = f"{len(values)} rows" + (" and its own report" if "report" in row["notes"] else "")
	return text + (f", VOID: {row['void']}" if row["void"] else "")


# --- what is asked for --------------------------------------------------------


def list_entries(known: dict[str, Entry], skipped: dict[str, str], history: History) -> int:
	"""The ids with what they cover and the last good result."""
	tags: dict[str, int] = {}
	for entry in known.values():
		for tag in entry.tags:
			tags[tag] = tags.get(tag, 0) + 1
	rows = []
	for entry in sorted(known.values(), key=lambda one: (one.kind == "suite", one.id)):
		if entry.kind == "suite" or entry.id in skipped:
			continue
		last = next(iter(reversed(history.good(entry.id, entry.was))), None)
		rows.append([entry.id, " ".join(entry.tags).ljust(18), (f"{last['at'][:10]} {said(last)}" if last else "").ljust(1)])
	width = max(len(row[0]) for row in rows)
	for name, held, last in rows:
		print(f"{name.ljust(width)}  {held}  {last}".rstrip())
	suites = sum(1 for entry in known.values() if entry.kind == "suite")
	print(f"\n{len(rows)} programs' entries, {suites} function benchmarks ('suite.*'), {len(skipped)} left out")
	print("tags: " + ", ".join(f"@{tag} {count}" for tag, count in sorted(tags.items())) + ", @affected")
	print("just bench ID, a 'pattern' or @tag measures. just bench --help says the rest")
	return 0


def read_signatures() -> dict[str, str]:
	"""What each built suite depends on, as one hash by its name. A change that a suite can feel changes it."""
	answer = subprocess.run(
		[str(builds.TREE / "tools/testrunner"), "--build", str(builds.TREE), "--list", "--benchmarks"],
		capture_output=True, text=True,
	)
	if answer.returncode != 0:
		raise Broken(f"testrunner --list failed:\n{answer.stderr[-2000:]}")
	pairs = (line.split(None, 1) for line in answer.stdout.splitlines() if line.strip())
	return {name.strip(): signature for signature, name in pairs}


def signature_of(entry: Entry, signatures: dict[str, str]) -> str:
	"""The signature of the suite an entry runs. Variants of one suite share it."""
	return signatures.get(entry.scene.split(":", 1)[1], "") if entry.kind == "suite" else ""


def affected_by(signatures: dict[str, str], known: dict[str, Entry], skipped: dict[str, str], history: History) -> list[Entry]:
	"""The suites that changed, or anything below them, since they were last measured."""
	found = []
	for entry in known.values():
		signature = signature_of(entry, signatures)
		last = next(iter(reversed(history.good(entry.id))), None)
		if signature and entry.id not in skipped and (not last or last["signature"] != signature):
			found.append(entry)
	return found


def compare_builds(session: Session, chosen: list[Entry], old: builds.Build, new: builds.Build, args: argparse.Namespace) -> int:
	"""Runs both builds in turns, so that both sides see the same hour of the machine."""
	print(f"A is {old.said()}\nB is {new.said()}\n")
	changed = 0
	for entry in chosen:
		scenes = [catalogue.scene_hash(entry, one.folder / "assets/examples") for one in (old, new)
			if (one.folder / "assets/examples" / entry.scene).is_file()]
		if len(scenes) < 2 or scenes[0] != scenes[1]:
			print(f"{entry.id}: not comparable, the scene {'changed' if len(scenes) == 2 else 'is not in both builds'}\n")
			continue
		pair_of = f"{old.program}-{new.program}"
		pairs: list[tuple[dict, dict]] = [] if args.again else finished_pairs(session, entry, pair_of)
		for number in range(len(pairs), args.pairs):
			sides = {"A": old, "B": new}
			got: dict[str, dict] = {}
			# The order swaps every pair, so that a machine that warms up favours neither.
			for side in ("AB", "BA")[number % 2]:
				got[side] = session.measure(entry, sides[side], pair={"of": pair_of, "number": number, "side": side})
				print(f"{entry.id} pair {number + 1} {side}: {said(got[side])}", flush=True)
			if not any(row["failed"] for row in got.values()):
				pairs.append((got["A"], got["B"]))
		if not pairs:
			print(f"{entry.id}: no pair of good runs\n")
			continue
		a, b = [one for one, _ in pairs], [one for _, one in pairs]
		if why := results.comparable(a[0], b[0], any_preset=True):
			print(f"{entry.id}: not comparable, {why}\n")
			continue
		found = results.compare(a, b, lambda name: session.history.spread(a[0], name))
		counts = [one for one in found if one.kind == "count"]
		moved = [one for one in found if one.verdict == "changed"]
		changed += sum(1 for one in moved if one.kind == "count")
		print(f"\n{entry.id}: {len(pairs)} pair(s), {len(moved)} of {len(found)} figures changed")
		if moved:
			print(results.moved(found))
		if unsure := [one for one in found if one.verdict == "no answer"]:
			print(
				f"  {len(unsure)} times without an answer, which takes {results.PAIRS_FOR_TIME} pairs that nothing disturbed. "
				f"{len(counts)} counts judged"
			)
		print(flush=True)
	return 1 if args.strict and changed else 0


def finished_pairs(session: Session, entry: Entry, pair_of: str) -> list[tuple[dict, dict]]:
	"""The good pairs of the same two programs and the same scene from before."""
	about: dict[int, dict[str, dict]] = {}
	for row in session.history.good(entry.id):
		pair = row.get("pair")
		if pair and pair["of"] == pair_of and row["machine"]["key"] == session.machine["key"]:
			about.setdefault((row["scene"], row["settings"], pair["number"]), {})[pair["side"]] = row
	return [(sides["A"], sides["B"]) for sides in about.values() if len(sides) == 2]


def measure_set(session: Session, chosen: list[Entry], build: builds.Build, single: bool, args: argparse.Namespace) -> int:
	"""Measures each entry once and says what its counts did since the last build that ran it."""
	rows: list[dict] = []
	changed = 0
	for at, entry in enumerate(chosen, 1):
		done = None if single or args.again else session.done(entry, build)
		row = done or session.measure(entry, build)
		rows.append(row)
		print(f"[{at}/{len(chosen)}] {entry.id}: {said(row)}{' (from before)' if done else ''}", flush=True)
		if row["failed"]:
			continue
		if single:
			print(f"\n{results.details(row)}")
		if not row["void"] and (cause := results.judge(row, LINE)):
			print(f"  below {LINE} fps. {cause}")
		before = [
			one for one in session.history.good(entry.id, entry.was)
			if one["program"] != row["program"] and one["at"] < row["at"] and not results.comparable(one, row)
		]
		if before:
			found = results.compare([before[-1]], [row], lambda name: session.history.spread(row, name))
			moved = [one for one in found if one.verdict == "changed"]
			changed += len(moved)
			if moved:
				print(f"  counts that changed since {before[-1]['build']} of {before[-1]['at'][:16]}\n{results.moved(found)}")
			quiet = [one for one in before if not one["void"]]
			if entry.kind == "suite" and quiet and not row["void"] and (text := results.leaning(quiet[-1], row)):
				print(f"  rows that took another time than at {quiet[-1]['build']} of {quiet[-1]['at'][:16]}, one run each\n{text}")
	good = [row for row in rows if not row["failed"]]
	if len(good) > 1:
		programs = [row for row in good if not row["id"].startswith("suite.")]
		if programs:
			print(f"\n{results.table(programs)}")
		if len(programs) > 2 and (text := results.shared_spans(programs)):
			print(f"\nspans that most of them share\n{text}")
	failed = [row for row in rows if row["failed"]]
	if failed:
		print("\nwithout a result\n" + "\n".join(f"  {row['id']}: {row['failed']}" for row in failed))
	return 1 if args.strict and (changed or failed) else 0


@contextlib.contextmanager
def alone():
	"""Two sessions at once would measure each other."""
	STORE.mkdir(parents=True, exist_ok=True)
	with (STORE / "lock").open("w") as file:
		try:
			fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
		except OSError as error:
			raise Broken("another `just bench` is measuring. Two at once would measure each other") from error
		yield


def pairs(text: str) -> int:
	if not text.isdigit() or not 1 <= int(text) <= 9:
		raise argparse.ArgumentTypeError(f"'{text}' is not a number from 1 to 9")
	return int(text)


def setting(text: str) -> tuple[str, str]:
	name, equals, value = text.partition("=")
	if not equals or not re.fullmatch(r"[A-Za-z_]\w*", name):
		raise argparse.ArgumentTypeError(f"'{text}' is not NAME=VALUE")
	return name, value


def main(arguments: list[str]) -> int:
	if any(one.split("=")[0] == "--a" for one in arguments):
		return commands.main(arguments)
	parser = argparse.ArgumentParser(
		prog="just bench", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
	)
	parser.add_argument("what", nargs="*", help="ids, 'patterns' or @tags")
	parser.add_argument("--against", metavar="BUILD", help="a kept build, a revision that was kept, or self")
	parser.add_argument("--pairs", type=pairs, default=3, help="runs of each side with --against, 1 to 9 (default 3)")
	parser.add_argument("--again", action="store_true", help="measure what this build already did as well")
	parser.add_argument("--strict", action="store_true", help="return 1 when a count changed or an entry failed")
	parser.add_argument("--keep", metavar="NAME", help="keep this build under a name")
	parser.add_argument(
		"--env", metavar="NAME=VALUE", action="append", default=[], type=setting,
		help="set a variable for the programs. Such runs are only compared with each other",
	)
	parser.add_argument("--preset", default=builds.PRESET, help="build and measure with another CMake preset (default bench)")
	parser.add_argument("--no-build", action="store_true", help="use the programs as they were built last")
	parser.add_argument("--page", action="store_true", help="write the history as one HTML file")
	parser.add_argument("--check", action="store_true", help="only check that the entries can be read")
	args = parser.parse_args(arguments)

	if args.preset != builds.PRESET:
		builds.use(args.preset)
	known, skipped = catalogue.load()
	for entry in known.values():
		entry.env |= dict(args.env)
	if args.check:
		print(f"{len(known)} entries, {len(skipped)} left out: all can be read")
		return 0
	history = History(HISTORY)
	if args.page:
		print(page.write(STORE / "page.html", history.rows, known))
		return 0
	if not args.what and not args.keep:
		return list_entries(known, skipped, history)

	with alone():
		affected = "@affected" in args.what
		wanted = [word for word in args.what if word != "@affected"]
		chosen = catalogue.choose(known, skipped, wanted) if wanted else []
		suites = [entry for entry in chosen if entry.kind == "suite"]
		if args.against and (suites or affected):
			raise Broken("function benchmarks are compared with their history. --against takes the entries of programs")
		signatures: dict[str, str] = {}
		if suites or affected:
			if not args.no_build:
				print("building the benchmark binaries", flush=True)
				binaries = {entry.scene.split(":")[0] for entry in (known.values() if affected else suites) if entry.kind == "suite"}
				present = {path.name for path in (builds.TREE / "bench").glob("bench_*")}
				builds.make(["testrunner", *sorted(binaries if not affected else (binaries & present) or binaries)])
			signatures = read_signatures()
		if affected:
			chosen += [entry for entry in affected_by(signatures, known, skipped, history) if entry not in chosen]
		session = Session(history, signatures)
		programs = [entry for entry in chosen if entry.kind != "suite"]
		build = builds.suites()
		if programs or args.keep:
			if not args.no_build:
				print("building the client and the server", flush=True)
				builds.make(["client", "server"])
			build = builds.keep(BUILDS, args.keep or "")
			print(f"measuring {build.said()}")
		if not chosen:
			return 0
		seconds = sum(runs.WARMUP + runs.measured(entry) + 5 for entry in programs) * (2 * args.pairs if args.against else 1)
		first = sum(1 for entry in chosen if not history.good(entry.id))
		print(
			f"{len(chosen)} entries" + (f", about {max(1, round(seconds / 60))} minutes" if programs else "")
			+ (f", {first} of them never measured before" if affected and first else ""), flush=True,
		)
		if args.against:
			return compare_builds(session, chosen, builds.find(BUILDS, args.against, build), build, args)
		single = len(chosen) == 1 and args.what == [chosen[0].id]
		return measure_set(session, chosen, build, single, args)


if __name__ == "__main__":
	runs.stop_on_signal()
	try:
		sys.exit(main(sys.argv[1:]))
	except Broken as error:
		print(error, file=sys.stderr)
		sys.exit(2)
	except KeyboardInterrupt:
		print("\nstopped. What was measured is kept, start it again to go on", file=sys.stderr)
		sys.exit(130)
	except BrokenPipeError:
		sys.exit(0)
