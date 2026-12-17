#!/usr/bin/env python3
"""Runs two commands in interleaved pairs and reports the paired differences.

Wall time on a shared machine moves more between minutes than most changes
move it, so A and B run back to back and only the difference inside a pair
counts. The order swaps every pair. User-mode counters come from `perf stat`
and need `perf_event_paranoid` at 2 or lower.

Each run gets its own directory, and `{out}` in a command is replaced by it.
Frame-graph windows a run leaves there are subtracted into ticks and compared
span by span, which is what `--profile-out` with `--profile-window 1` writes:

    scripts/ab-bench.py --pairs 4 --skip 20 \\
        --a 'old/server --game demo.luau --ticks 300 --unpaced --profile-out {out}/run.folded --profile-window 1' \\
        --b 'new/server --game demo.luau --ticks 300 --unpaced --profile-out {out}/run.folded --profile-window 1'

`--number NAME=REGEX` compares a number the command prints, and `--equal REGEX`
fails the run when the text it finds differs between any two runs, for a hash
of the result. Without `--b` the same report is printed for one command.
"""

from __future__ import annotations

import argparse
import importlib.util
import os
import re
import shlex
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

COUNTERS = {
	"instructions:u": "instructions",
	"cycles:u": "cycles",
	"cache-misses:u": "cache misses",
	"task-clock": "cpu ms",
}

# The span a frame graph files the workers' share of a dispatch under.
WORKER_SPAN = "jobs.helpers"

# Differences at or under this many pairs on one side say nothing about the sign.
MINIMUM_PAIRS = 3


def LoadFlamegraph():
	"""The folded-file reader, which lives in a script and not a package."""
	path = Path(__file__).with_name("flamegraph.py")
	spec = importlib.util.spec_from_file_location("flamegraph", path)
	assert spec is not None and spec.loader is not None
	module = importlib.util.module_from_spec(spec)
	spec.loader.exec_module(module)
	return module


def Percentile(values: list[float], share: float) -> float:
	ordered = sorted(values)
	return ordered[min(len(ordered) - 1, int(share * len(ordered)))] if ordered else 0.0


def SpanTicks(folder: Path, skip: int) -> dict[str, list[float]]:
	"""Span name -> inclusive milliseconds for each tick after the first `skip`.

	A span nested in one of the same name is counted once. What other threads did
	is under `WORKER_SPAN` and is not time the tick took, so it has its own row and
	is in no other.
	"""
	windows = [path for path in folder.glob("*.window*.folded") if ".process" not in path.name]
	if not windows:
		return {}
	readings, sizes = LoadFlamegraph().PerFrameAverages(windows)
	spans: dict[str, list[float]] = {}
	for stack, values in readings.items():
		names = [name for name in stack.split(";") if name]
		counted = {WORKER_SPAN} if WORKER_SPAN in names else set(names) | {"(whole tick)"}
		for name in counted:
			series = spans.setdefault(name, [0.0] * len(sizes))
			for at, value in enumerate(values):
				series[at] += value / 1000.0
	return {name: series[skip:] for name, series in spans.items()}


class Run:
	"""One finished run: its scalar readings, its spans and its matched text."""

	def __init__(self, command: str, label: str, options: argparse.Namespace) -> None:
		with tempfile.TemporaryDirectory(prefix="ab-bench-") as name:
			folder = Path(name)
			counted = folder / "perf.csv"
			arguments = shlex.split(command.replace("{out}", str(folder)))
			if not options.no_counters:
				arguments = [
					"perf", "stat", "-x", ",", "-o", str(counted), "-e", ",".join(COUNTERS), "--", *arguments
				]
			started = time.monotonic()
			done = subprocess.run(arguments, capture_output=True, text=True, errors="replace")
			self.Numbers: dict[str, float] = {"wall ms": (time.monotonic() - started) * 1000.0}
			output = done.stdout + done.stderr
			if done.returncode != 0:
				raise SystemExit(f"{label} exited {done.returncode}:\n{output[-4000:]}")
			if counted.is_file():
				for line in counted.read_text().splitlines():
					fields = line.split(",")
					if len(fields) > 2 and fields[2] in COUNTERS:
						try:
							self.Numbers[COUNTERS[fields[2]]] = float(fields[0])
						except ValueError:
							pass
			for number in options.number:
				title, pattern = number.split("=", 1)
				found = [float(value) for value in re.findall(pattern, output)]
				if not found:
					raise SystemExit(f"{label}: nothing printed matches {pattern}\n{output[-2000:]}")
				self.Numbers[title] = statistics.median(found)
			self.Equal = [re.findall(pattern, output) for pattern in options.equal]
			self.Spans = SpanTicks(folder, options.skip)


def Compare(title: str, a: list[float], b: list[float]) -> str:
	"""One row: both medians, the median paired change and how many pairs agree."""
	base, other = statistics.median(a), statistics.median(b)
	changes = [100.0 * (right - left) / left for left, right in zip(a, b) if left > 0]
	if not changes:
		return f"{title:<44} {base:>14.3f} {other:>14.3f}"
	middle = statistics.median(changes)
	agree = sum(1 for change in changes if (change < 0) == (middle < 0))
	sure = "" if len(changes) >= MINIMUM_PAIRS and agree == len(changes) else "  ?"
	return (
		f"{title:<44} {base:>14.3f} {other:>14.3f} {middle:>+8.1f}% "
		f"{min(changes):>+8.1f}% {max(changes):>+8.1f}% {agree:>3}/{len(changes)}{sure}"
	)


def main() -> int:
	parser = argparse.ArgumentParser(description="Compare two commands in interleaved pairs.")
	parser.add_argument("--a", required=True, help="the baseline command")
	parser.add_argument("--b", help="the changed command; leave out to report on one")
	parser.add_argument("--pairs", type=int, default=5)
	parser.add_argument("--skip", type=int, default=0, help="ticks to drop from the front of a capture")
	parser.add_argument("--top", type=int, default=30, help="spans to list")
	parser.add_argument("--span", default="", help="list only spans matching this regular expression")
	parser.add_argument("--number", action="append", default=[], metavar="NAME=REGEX")
	parser.add_argument("--equal", action="append", default=[], metavar="REGEX")
	parser.add_argument("--no-counters", action="store_true", help="run without perf stat")
	options = parser.parse_args()

	runs: dict[str, list[Run]] = {"A": [], "B": []}
	commands = {"A": options.a, "B": options.b}
	sides = ["A", "B"] if options.b else ["A"]
	print(f"load before {os.getloadavg()[0]:.1f}")
	for pair in range(options.pairs):
		for side in sides if pair % 2 == 0 else reversed(sides):
			runs[side].append(Run(commands[side], side, options))
			print(f"pair {pair + 1} {side} wall {runs[side][-1].Numbers['wall ms']:.0f} ms", file=sys.stderr)
	print(f"load after  {os.getloadavg()[0]:.1f}")

	same = all(run.Equal == runs["A"][0].Equal for side in sides for run in runs[side])
	if options.equal:
		print("results equal" if same else "RESULTS DIFFER")

	spans = [name for name in runs["A"][0].Spans if re.search(options.span, name)]
	spans.sort(key=lambda name: -statistics.fmean(runs["A"][0].Spans[name] or [0.0]))
	spans = spans[: options.top]
	if options.b:
		header = f"{'A':>14} {'B':>14} {'change':>9} {'low':>9} {'high':>9} pairs"
		print(f"\n{'per run':<44} {header}")
		for name in runs["A"][0].Numbers:
			print(Compare(name, *([run.Numbers.get(name, 0.0) for run in runs[side]] for side in sides)))
		for share, title in ((None, "span mean ms"), (0.5, "span p50 ms"), (0.99, "span p99 ms")):
			if not spans:
				break
			print(f"\n{title:<44} {header}")
			for name in spans if share is None else spans[:6]:
				columns = []
				for side in sides:
					series = [run.Spans.get(name) or [0.0] for run in runs[side]]
					columns.append(
						[statistics.fmean(s) if share is None else Percentile(s, share) for s in series]
					)
				print(Compare(name, *columns))
		return 0 if same else 1

	print(f"\n{'per run, median':<44} {'A':>14}")
	for name in runs["A"][0].Numbers:
		print(f"{name:<44} {statistics.median(run.Numbers[name] for run in runs['A']):>14.3f}")
	if spans:
		print(f"\n{'span, ms per tick':<44} {'mean':>9} {'p50':>9} {'p99':>9} {'max':>9}")
		for name in spans:
			series = [value for run in runs["A"] for value in run.Spans.get(name, [])]
			print(
				f"{name:<44} {statistics.fmean(series):>9.2f} {Percentile(series, 0.5):>9.2f} "
				f"{Percentile(series, 0.99):>9.2f} {max(series):>9.2f}"
			)
	return 0 if same else 1


if __name__ == "__main__":
	sys.exit(main())
