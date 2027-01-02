#!/usr/bin/env python3
"""Finds the bars of both frame graphs that cost the most, over any number of demos.

    just bottlenecks demo.island            one demo
    just bottlenecks @big demo.planet       a set, and one more
    just bottlenecks --parse                reads the last dumps again, without a run

Each demo runs twice without a window. The first run writes a snapshot of the CPU frame
graph every second and the time of every GPU pass in every frame. The second folds the
stacks, which say where a bar stands and how much of it is its own.

Of the last five seconds it takes the longest reading of each bar in each second, which is
what the panels show at `1 s` and `max`. `worst` is the largest of the five and `typical`
the middle one. `median` is of the frames it ran in. A bar far above its median has spikes,
or lost the card or its core to another program: a block of 1 to 4 ms that lands in one GPU
pass after another is not the engine's. `mean` is for each drawn frame.

Everything is kept under `.cache/bench/bottlenecks/`: `bars.json` for a script, `bars.md`
for a person and the dumps of each demo. Times hold for one machine and one load.
"""

from __future__ import annotations

import argparse
import csv
from dataclasses import asdict, dataclass, field
import json
from pathlib import Path
import statistics
import sys
import time

import bench
import builds
import catalogue
from catalogue import Broken, Entry
from machine import Watch, void_reason
import runs

# Seconds that are left out. A big world still streams its ground in after ten.
WARMUP = 20
WINDOWS = 5
# A snapshot after a long frame of loading covers less than its second and is no window.
WHOLE_WINDOW = 0.8
# A bar has to reach this in some second to be listed, in milliseconds.
LISTED = 0.05
STORE = bench.STORE / "bottlenecks"
# A span that a second did not have: frames, mean, longest and median.
ABSENT = (0, 0.0, 0.0, 0.0)


@dataclass
class Bar:
	"""One bar in one demo. Times are milliseconds."""

	name: str
	side: str
	demo: str
	# The longest reading in each window.
	windows: list[float]
	mean: float
	# Of the frames it ran in. On the CPU it is the middle one of the windows' medians.
	median: float
	# Its own time without the bars below it, for each drawn frame. The GPU has no tree.
	own: float = 0.0
	# Where most of its own time was spent, outermost first.
	path: str = ""
	worst: float = field(init=False)
	typical: float = field(init=False)

	def __post_init__(self) -> None:
		self.worst, self.typical = max(self.windows), statistics.median(self.windows)


# --- running ------------------------------------------------------------------


def dump(entry: Entry, build: Path, folder: Path) -> None:
	"""Runs a demo twice and leaves its dumps in `folder`. Raises `Failed`."""
	folder.mkdir(parents=True, exist_ok=True)
	for old in folder.iterdir():
		old.unlink()
	seconds = WARMUP + WINDOWS + 1
	base = [*runs.staged_client(entry, build), *entry.args, "--profile-seconds", str(seconds)]

	def once(name: str, more: list[str]) -> None:
		with Watch() as watch, runs.Programs(folder, entry, watch) as programs:
			programs.start(name, [*base, *more], build)
			programs.end(name, seconds + runs.PATIENCE)
			ended = time.monotonic()
			machine = watch.measured(ended - WINDOWS, ended)
		(folder / f"{name}.machine.json").write_text(json.dumps(machine, indent="\t"), encoding="utf-8")

	once("snapshots", [
		"--profile-snapshot", str(folder / "frame.txt"), "--profile-snapshot-interval", "1",
		"--frame-timings", str(folder / "timings.csv"),
	])
	times = drawn_frames(folder / "timings.csv")
	first = next(frame for frame, at in times if at >= times[-1][1] - WINDOWS)
	# Folding costs time and other programs come and go, so it may take longer to get as far.
	seconds += WARMUP
	base[-1] = str(seconds)
	once("folded", [
		"--profile-folded", str(folder / "stacks.folded"), "--profile-folded-from", str(first),
		"--frame-timings", str(folder / "folded.csv"),
	])
	(folder / "first").write_text(str(first), encoding="utf-8")


# --- reading ------------------------------------------------------------------


def drawn_frames(path: Path) -> list[tuple[int, float]]:
	"""Each drawn frame and the second it ended in, counted from the first."""
	frames, now = [], 0.0
	with path.open(encoding="utf-8") as file:
		for row in csv.DictReader(file):
			now += float(row["interval_ms"] or 0.0) / 1000.0
			frames.append((int(row["frame"]), now))
	if not frames:
		raise runs.Failed(f"{path} holds no frame")
	return frames


def read_snapshot(path: Path) -> tuple[float, dict[str, tuple[int, float, float, float]]]:
	"""The seconds a snapshot covers, and the frames, mean, longest and median reading of each span."""
	covered, spans, inside = 0.0, {}, False
	for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
		if line.startswith("window "):
			covered = float(line.split(" over ")[1].split()[0])
		elif line.startswith("span "):
			inside = True
		elif inside and not line.strip():
			break
		elif inside and (match := runs.SPAN_ROW.match(line)):
			median = float(line.split()[-3])
			spans[match["name"].strip()] = (int(match["frames"]), float(match["mean"]), float(match["max"]), median)
	return covered, spans


def read_stacks(path: Path) -> dict[str, tuple[float, str]]:
	"""The own microseconds of each span over all its places, and the place that had the most of them."""
	total: dict[str, float] = {}
	place: dict[str, tuple[float, str]] = {}
	for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
		stack, _, number = line.rpartition(" ")
		if not stack:
			continue
		name, own = stack.rsplit(";", 1)[-1], float(number)
		total[name] = total.get(name, 0.0) + own
		if own > place.get(name, (-1.0, ""))[0]:
			place[name] = (own, stack)
	return {name: (own, place[name][1]) for name, own in total.items()}


def cpu_bars(demo: str, folder: Path) -> list[Bar]:
	numbered = sorted(folder.glob("frame-*.txt"), key=lambda one: int(one.stem.split("-")[1]))
	windows = [spans for covered, spans in map(read_snapshot, numbered) if covered >= WHOLE_WINDOW][-WINDOWS:]
	if len(windows) < WINDOWS:
		raise runs.Failed(f"{demo} has {len(windows)} whole seconds and not {WINDOWS}")
	first = int((folder / "first").read_text(encoding="utf-8"))
	folded = max(1, sum(1 for frame, _ in drawn_frames(folder / "folded.csv") if frame >= first))
	stacks = read_stacks(folder / "stacks.folded")
	drawn = max(1, sum(one.get(runs.DRAWN_SPAN, ABSENT)[0] for one in windows))
	bars = []
	for name in {name for one in windows for name in one}:
		if name.startswith("gpu "):
			continue
		rows = [one.get(name, ABSENT) for one in windows]
		own, path = stacks.get(name, (0.0, ""))
		bars.append(Bar(
			name, "cpu", demo, [row[2] for row in rows], sum(row[0] * row[1] for row in rows) / drawn,
			statistics.median(row[3] for row in rows), own / 1000.0 / folded, path
		))
	return bars


def gpu_bars(demo: str, folder: Path) -> list[Bar]:
	times = dict(drawn_frames(folder / "timings.csv"))
	end = max(times.values())
	longest: dict[str, list[float]] = {}
	times_of: dict[str, list[float]] = {}
	read: set[int] = set()
	with (folder / "timings.csv.passes.csv").open(encoding="utf-8") as file:
		for row in csv.DictReader(file):
			frame = int(row["frame"])
			window = int(end - times.get(frame, -1e9))
			if window >= WINDOWS or not row["gpu_ms"]:
				continue
			spent = float(row["gpu_ms"])
			read.add(frame)
			highs = longest.setdefault(row["pass"], [0.0] * WINDOWS)
			highs[WINDOWS - 1 - window] = max(highs[WINDOWS - 1 - window], spent)
			times_of.setdefault(row["pass"], []).append(spent)
	return [
		Bar(name, "gpu", demo, highs, sum(times_of[name]) / len(read), statistics.median(times_of[name]))
		for name, highs in longest.items()
	]


# --- telling ------------------------------------------------------------------


def table(bars: list[Bar], side: str, most: int) -> list[str]:
	"""One row for each bar with the demo it is slowest in, the largest first."""
	named: dict[str, list[Bar]] = {}
	for bar in bars:
		if bar.side == side and bar.worst >= LISTED:
			named.setdefault(bar.name, []).append(bar)
	rows = sorted(named.values(), key=lambda all_: -max(one.typical for one in all_))
	lines = ["| Bar | Typical max | Worst | Median | Mean | Own | Demo | Also in |", "|---|--:|--:|--:|--:|--:|---|---|"]
	for all_ in rows[:most]:
		all_.sort(key=lambda one: -one.typical)
		top = all_[0]
		also = ", ".join(f"{one.demo} {one.typical:.2f}" for one in all_[1:4])
		own = f"{top.own:.2f}" if side == "cpu" else ""
		lines.append(f"| `{top.name}` | {top.typical:.2f} | {top.worst:.2f} | {top.median:.2f} | {top.mean:.2f} | {own} | {top.demo} | {also} |")
	return lines + ([f"", f"{len(rows) - most} smaller ones are in `bars.json`."] if len(rows) > most else [])


def disturbed(folder: Path) -> str:
	"""What else ran beside the snapshots, or nothing. The longest readings suffer first."""
	return void_reason(json.loads((folder / "snapshots.machine.json").read_text(encoding="utf-8")))


def report(entries: list[str], most: int) -> str:
	bars: list[Bar] = []
	spoiled = []
	for demo in entries:
		try:
			bars += cpu_bars(demo, STORE / demo) + gpu_bars(demo, STORE / demo)
			if reason := disturbed(STORE / demo):
				spoiled.append(f"- {demo}: {reason}")
		except (OSError, ValueError, runs.Failed) as error:
			print(f"{demo} left out: {error}", file=sys.stderr)
	(STORE / "bars.json").write_text(json.dumps([asdict(bar) for bar in bars], indent="\t"), encoding="utf-8")
	text = "\n".join([
		"# Bars of the frame graphs", "",
		f"Milliseconds over {WINDOWS} seconds, at `1 s` and `max`. Demos: {', '.join(entries)}.", "",
		*(["Disturbed runs, whose longest times are not to be trusted:", *spoiled, ""] if spoiled else []),
		"## GPU", "", *table(bars, "gpu", most), "", "## CPU", "", *table(bars, "cpu", most), "",
	])
	(STORE / "bars.md").write_text(text, encoding="utf-8")
	return text


def main(arguments: list[str]) -> int:
	parser = argparse.ArgumentParser(
		prog="just bottlenecks", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
	)
	parser.add_argument("ids", nargs="*", help="ids, 'patterns' or @tags of `just bench` that are demos")
	parser.add_argument("--parse", action="store_true", help="read the dumps that are there and run nothing")
	parser.add_argument("--top", type=int, default=60, help="rows in each table (default 60)")
	parser.add_argument("--preset", default=builds.PRESET, help="build and run another CMake preset (default bench)")
	parser.add_argument("--no-build", action="store_true", help="use the client as it was built last")
	parser.add_argument("--tree", type=Path, help="use the client of this folder, such as a copy of a build, and build nothing")
	args = parser.parse_args(arguments)

	if not args.parse:
		if not args.ids:
			raise Broken("name a demo, such as demo.island or @big")
		if args.preset != builds.PRESET:
			builds.use(args.preset)
		tree = args.tree.resolve() if args.tree else builds.TREE
		known, skipped = catalogue.load()
		chosen = [entry for entry in catalogue.choose(known, skipped, args.ids) if entry.kind == "demo"]
		if not chosen:
			raise Broken("none of these is a demo, and only a client has both frame graphs")
		with bench.alone():
			if not (args.no_build or args.tree):
				builds.make(["client"])
			if not (tree / "client/client").is_file():
				raise Broken(f"there is no client in {tree}")
			for entry in chosen:
				print(f"running {entry.id}", file=sys.stderr, flush=True)
				try:
					dump(entry, tree, STORE / entry.id)
				except runs.Failed as error:
					print(f"{entry.id}: {error}", file=sys.stderr)
	print(report(sorted(path.parent.name for path in STORE.glob("*/stacks.folded")), args.top))
	print(f"kept in {STORE}", file=sys.stderr)
	return 0


if __name__ == "__main__":
	runs.stop_on_signal()
	try:
		sys.exit(main(sys.argv[1:]))
	except Broken as error:
		print(error, file=sys.stderr)
		sys.exit(2)
	except KeyboardInterrupt:
		sys.exit(130)
	except BrokenPipeError:
		sys.exit(0)
