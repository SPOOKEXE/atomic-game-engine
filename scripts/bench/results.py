"""Keeps results, says which may be compared, and judges what moved."""

from __future__ import annotations

from dataclasses import dataclass
import json
import math
from pathlib import Path
import re
import statistics

SCHEMA = 1

# The least a figure has to move by before it is called changed.
LEAST = {"count": 0.01, "time": 0.03}
# Pairs that have to agree before a time may be called changed.
PAIRS_FOR_TIME = 3
# Figures too small to mean anything, by the end of their name.
FLOORS = {"_growth_per_second": 65536.0, "_ms": 0.02, "_allocated_bytes_per_frame": 1024.0, "_bytes_per_second": 512.0}
# What the program was told, or what the measuring itself needs.
NOT_JUDGED = ("tick_rate_hz", "cpu_profiler_bytes")


@dataclass(frozen=True)
class Figure:
	"""How one number is read: `count` repeats from run to run, `time` does not."""

	kind: str
	unit: str


def figure(name: str) -> Figure | None:
	"""What a value is, by its name. Nothing for one that is only shown."""
	name = name.removeprefix("server_")
	if name in NOT_JUDGED:
		return None
	if name.startswith("ns_"):
		return Figure("time", "ns")
	if name in ("fps", "ticks_per_second"):
		return Figure("time", "/s")
	if name == "late_percent":
		return Figure("time", "%")
	if "_ms" in name:
		return Figure("time", "ms")
	if name == "tick_overruns_per_tick":
		return Figure("time", "/tick")
	return Figure("count", "B" if "bytes" in name or "growth" in name else "")


def show(value: float | None, unit: str) -> str:
	if value is None:
		return "-"
	if unit == "B":
		for size, letter in ((1 << 30, "GB"), (1 << 20, "MB"), (1 << 10, "KB")):
			if abs(value) >= size:
				return f"{value / size:.2f} {letter}"
		return f"{value:.0f} B"
	if unit == "ns":
		for size, letter in ((1e9, "s"), (1e6, "ms"), (1e3, "us")):
			if abs(value) >= size:
				return f"{value / size:.2f} {letter}"
		return f"{value:.0f} ns"
	digits = 0 if abs(value) >= 1000 else 1 if abs(value) >= 100 else 2
	return f"{value:.{digits}f}" + (f" {unit}" if unit in ("ms", "%") else "")


# --- the history --------------------------------------------------------------


class History:
	"""One JSON object a line, only ever added to."""

	def __init__(self, path: Path) -> None:
		self.path = path
		self.rows: list[dict] = []
		if path.is_file():
			for line in path.read_text(encoding="utf-8").splitlines():
				try:
					row = json.loads(line)
				except json.JSONDecodeError:
					# The last line of a session that was killed while it wrote.
					continue
				if row.get("schema") == SCHEMA:
					self.rows.append(row)

	def add(self, row: dict) -> None:
		self.path.parent.mkdir(parents=True, exist_ok=True)
		text = json.dumps({"schema": SCHEMA, **row}, separators=(",", ":"))
		# A line that was cut off must not swallow this one.
		broken = self.path.is_file() and self.path.stat().st_size and not self.path.read_bytes().endswith(b"\n")
		with self.path.open("a", encoding="utf-8") as file:
			file.write(("\n" if broken else "") + text + "\n")
		self.rows.append({"schema": SCHEMA, **row})

	def good(self, name: str, was: list[str] | tuple = ()) -> list[dict]:
		"""The runs of an entry that ended well, oldest first. `was` are ids it had before.

		A void run is among them: what it counted holds, only its times do not.
		"""
		return [row for row in self.rows if row["id"] in (name, *was) and not row["failed"]]

	def spread(self, row: dict, name: str) -> float:
		"""How far equal runs of this entry lay apart, as a part of the figure. Zero when none are known."""
		groups: dict[str, list[float]] = {}
		timed = (kind := figure(name)) is not None and kind.kind == "time"
		for other in self.good(row["id"]):
			if comparable(row, other) == "" and name in other["values"] and not (timed and other["void"]):
				groups.setdefault(other["program"], []).append(other["values"][name])
		return max((apart(values) for values in groups.values() if len(values) > 1), default=0.0)


def apart(values: list[float]) -> float:
	middle = abs(statistics.median(values))
	return (max(values) - min(values)) / middle if middle else 0.0


def comparable(a: dict, b: dict, any_preset: bool = False) -> str:
	"""Why two runs are not to be compared, or nothing. Two presets are only compared when that is asked for."""
	for name, said in (
		("scene", "the scene changed"), ("settings", "the settings differ"), ("content", "the content differs"),
	):
		if a[name] != b[name]:
			return said
	if not any_preset and a.get("preset", "bench") != b.get("preset", "bench"):
		return "the presets differ"
	return "" if a["machine"]["key"] == b["machine"]["key"] else "another machine"


# --- judging ------------------------------------------------------------------


@dataclass
class Change:
	"""One figure of A and B. `verdict` is `changed`, `same` or `no answer`."""

	name: str
	kind: str
	unit: str
	a: float
	b: float
	part: float
	verdict: str


def small(name: str, *values: float) -> bool:
	floor = max((limit for end, limit in FLOORS.items() if name.endswith(end)), default=0.0)
	return all(abs(value) <= floor for value in values)


def leaning(before: dict, after: dict, least: float = 0.1) -> str:
	"""The rows of a function benchmark whose time moved by more than a tenth between two runs.

	A row is the fastest of several samples, which one run each says little about
	below that. Three pairs of programs are what `compare` wants before it judges.
	"""
	lines = []
	for name in before["values"].keys() & after["values"].keys():
		old, new = before["values"][name], after["values"][name]
		if old > 0 and abs(new / old - 1) > least:
			lines.append((abs(new / old - 1), f"    {name[3:]}: {show(old, 'ns')} to {show(new, 'ns')}, {100 * (new / old - 1):+.0f} %"))
	return "\n".join(text for _, text in sorted(lines, reverse=True))


def compare(a: list[dict], b: list[dict], spread) -> list[Change]:
	"""What moved from A to B. The lists are in pairs: `a[i]` ran next to `b[i]`.

	`spread(name)` is how far equal runs lay apart before. A count is changed when
	it moved further than that. A time is only judged from three pairs on that
	nothing disturbed: all of them have to agree and the two groups must not
	overlap, since three times the same sign alone comes up in one of four figures
	by chance.
	"""
	changes = []
	quiet = [at for at, sides in enumerate(zip(a, b)) if not any(run["void"] for run in sides)]
	names = [name for name in a[0]["values"] if all(name in run["values"] for run in [*a, *b])]
	for name in names:
		if (kind := figure(name)) is None:
			continue
		taken = quiet if kind.kind == "time" and quiet else range(len(a))
		left, right = ([runs[at]["values"][name] for at in taken] for runs in (a, b))
		base, other = statistics.median(left), statistics.median(right)
		if small(name, *left, *right):
			continue
		part = (other - base) / abs(base) if base else math.inf if other else 0.0
		limit = max(LEAST[kind.kind], spread(name), apart(left), apart(right))
		if kind.kind == "count":
			verdict = "changed" if abs(part) > limit else "same"
		elif len(quiet) < PAIRS_FOR_TIME:
			verdict = "no answer"
		else:
			agree = all(y > x for x, y in zip(left, right)) or all(y < x for x, y in zip(left, right))
			clear = max(left) < min(right) or max(right) < min(left)
			verdict = "changed" if agree and clear and abs(part) > LEAST["time"] else "same"
		changes.append(Change(name, kind.kind, kind.unit, base, other, part, verdict))
	return changes


# --- text ---------------------------------------------------------------------

# The columns of a set's table. The rest is in the report of one entry and in the history.
COLUMNS = (
	("fps", "fps"), ("cpu_ms_p50", "CPU ms p50"), ("cpu_ms_p99", "p99"), ("gpu_ms_p50", "GPU ms p50"), ("gpu_ms_p99", "p99"),
	("tick_ms_p50", "tick ms p50"), ("tick_ms_p99", "p99"),
	("upload_bytes_per_frame", "to card a frame"), ("download_bytes_per_frame", "from card a frame"),
	("cpu_allocated_bytes_per_frame", "heap churn a frame"), ("cpu_live_bytes", "heap live"), ("gpu_live_bytes", "card live"),
)


def grid(rows: list[list[str]]) -> str:
	"""Columns as wide as they have to be, the first to the left and the others to the right."""
	widths = [max(len(row[at]) for row in rows) for at in range(len(rows[0]))]
	return "\n".join(
		"  ".join(cell.ljust(width) if at == 0 else cell.rjust(width) for at, (cell, width) in enumerate(zip(row, widths))).rstrip()
		for row in rows
	)


def table(rows: list[dict]) -> str:
	"""One line a run, with the columns that at least one of them has."""
	used = [(name, title) for name, title in COLUMNS if any(name in row["values"] for row in rows)]
	lines = [["id", *(title for _, title in used), ""]]
	for row in rows:
		cells = [show(row["values"].get(name), figure(name).unit).removesuffix(" ms") for name, _ in used]
		lines.append([row["id"], *cells, "VOID" if row["void"] else "FAILED" if row["failed"] else ""])
	return grid(lines)


def moved(changes: list[Change], verdict: str = "changed") -> str:
	"""The figures with one verdict, the ones that moved most first."""
	rows = sorted((one for one in changes if one.verdict == verdict), key=lambda one: -abs(one.part))
	return grid([
		[f"  {one.name}", show(one.a, one.unit), "->", show(one.b, one.unit), f"{100.0 * one.part:+.1f} %"] for one in rows
	]) if rows else ""


def judge(row: dict, line: float) -> str:
	"""What to make faster in a run below the rate, or nothing.

	A card at a low load clocks itself down and its times grow, so times are only
	read as a cause when the rate was missed.
	"""
	values, notes = row["values"], row["notes"]
	if values.get("fps", line) >= line:
		return ""
	period = 1000.0 / line
	named = lambda pairs: ", ".join(f"{name} {ms:.2f} ms" for name, ms in pairs[:3]) or "nothing named"
	if values.get("gpu_ms_mean", 0.0) > period:
		return f"graphics card: {named(notes['passes'])}"
	if values["cpu_ms_mean"] > period:
		return f"processor: {named(notes['spans'])}"
	if values["cpu_ms_p99"] > period:
		return f"processor in some frames: {named(notes['spikes'])}"
	if values.get("gpu_ms_p99", 0.0) > period:
		return f"graphics card in some frames: {named(notes['passes'])}"
	return "waits: neither the card nor the processor needs the whole time of a frame"


def updates(notes: dict) -> list[list[str]]:
	"""The places that worked on rows and changed few or none of them. Runs kept from before they were counted have none."""
	frames = max(1, notes.get("update_frames", 0))
	return [
		[one["name"], one["verdict"], f"{one['hits'] / frames:.1f} calls",
		 *([f"{one['visited'] / frames:.0f} rows", f"{one['changed'] / frames:.1f} new"] if "visited" in one else ["", ""])]
		for one in notes.get("updates", [])
	]


def details(row: dict) -> str:
	"""Everything about one run that a person can act on."""
	values, notes, machine = row["values"], row["notes"], row["machine_state"]
	out = []
	if row["id"].startswith("suite."):
		width = max(len(name) for name in values)
		rows = [f"  {name[3:].ljust(width)}  {show(value, 'ns'):>12}" for name, value in values.items()]
		return "\n".join([*rows, *([f"  its own report: {notes['report']}"] if "report" in notes else [])])
	known = [[f"  {name}", show(value, kind.unit)] for name, value in values.items() if (kind := figure(name))]
	# What rounds to nothing is counted and not listed: most entries leave whole systems idle.
	shown = [row for row in known if re.search(r"[1-9]", row[1])]
	out.append(grid(shown) + (f"\n  {len(known) - len(shown)} more are zero" if len(shown) < len(known) else ""))
	each = "tick" if "tick_ms_p50" in values else "frame"
	frames = notes["frames"]
	lists = (
		("passes on the card, ms a frame", [[name, f"{ms:.3f}"] for name, ms in notes.get("passes", [])]),
		("spans, ms a frame, with what is inside them", [[name, f"{ms:.3f}"] for name, ms in notes.get("spans", [])]),
		(f"to and from the card a {each}", [
			[one["label"], f"{show(one['upload_bytes'] / frames, 'B')} up", f"{show(one['download_bytes'] / frames, 'B')} down",
			 f"{one['wait_ms'] / frames:.3f} ms waited"] for one in notes["traffic"]
		]),
		(f"updated for nothing, a {each}, counted before the measured time. `just updates {row['id']}` lists all", updates(notes)),
		("heap held", [[one["path"], show(one["live_bytes"], "B")] for one in notes["heap_live"]]),
		(f"heap churned a {each}", [
			[one["path"], show(one["allocated_bytes"] / frames, "B"), f"{one['allocations'] / frames:.1f} blocks"]
			for one in notes["heap_churn"]
		]),
		("heap that grew", [
			[one["path"], f"{show(one['bytes_per_second'], 'B')} a second", f"fit {one['fit']:.2f}"]
			for one in notes["heap_growth"] if one["bytes_per_second"] > FLOORS["_growth_per_second"]
		]),
	)
	for title, rows in lists:
		if rows:
			out += ["", title, grid([[f"  {row[0]}", *row[1:]] for row in rows])]
	said = lambda name, form, unit: f"{machine[name]:{form}} {unit}" if name in machine else "not measured"
	out += [
		"", "the machine meanwhile, every program on it counted",
		f"  card at {said('clock_mhz', '.0f', 'MHz')}, load {said('card_load', '.0f', '%')}, {said('watts', '.0f', 'W')}, "
		f"{said('celsius', '.0f', 'C')}",
		f"  bus to the card {said('bus_to_card_mb_s', '.0f', 'MB/s')}, from it {said('bus_from_card_mb_s', '.0f', 'MB/s')}",
		f"  this run used {said('own_cores', '.2f', 'cores')}, others {said('other_cores', '.2f', 'cores')}",
		f"  its main thread stood ready without a core for {said('starved_percent', '.1f', '%')} of the time",
	]
	if notes["dropped"]:
		out += ["", "figures that are not whole: " + ", ".join(f"{count} {name} lost" for name, count in notes["dropped"].items())]
	return "\n".join(out)


def shared_spans(rows: list[dict]) -> str:
	"""The spans that are dear in the most demos, which is where one change helps everywhere."""
	hits: dict[str, list[float]] = {}
	for row in rows:
		for name, ms in row["notes"].get("spans", []):
			hits.setdefault(name, []).append(ms)
	best = sorted(hits.items(), key=lambda one: (-len(one[1]), -sum(one[1])))[:10]
	return grid([[f"  {name}", f"{len(times)} demos", f"{sum(times):.2f} ms together"] for name, times in best]) if best else ""
