"""Runs one entry once and turns what the programs wrote into numbers.

Every number comes from the engine: the benchmark report of the client and the
server, the frame timings, the frame graph and the rows of a benchmark binary.
"""

from __future__ import annotations

import csv
import json
import math
import os
from pathlib import Path
import re
import signal
import statistics
import subprocess
import time

from catalogue import Entry
from machine import Watch

# A run is one measured minute after ten seconds that are left out. They are
# fixed, because runs of different lengths do not compare.
WARMUP = 10
MEASURED = 60
WIDTH, HEIGHT, RATE = 2560, 1440, 240
# Samples of each row of a function benchmark.
SAMPLES = 7
SAMPLES_BEFORE = 2

REPORT_SCHEMA = 2
# Seconds a program may take beyond the seconds it runs: loading, and closing.
PATIENCE = 180

# Rows of the frame graph's table of spans: name, frames, mean, p50, p99, max.
SPAN_ROW = re.compile(r"^(?P<name>.+?)\s+(?P<frames>\d+)\s+(?P<mean>[0-9.]+)\s+[0-9.]+\s+[0-9.]+\s+(?P<max>[0-9.]+)$")
WINDOW_ROW = re.compile(r"^window\s+(?P<frames>\d+) frames")
DRAWN_SPAN = "Renderer::Render views"
# Spans that only hold other spans: the work inside them is what can be made faster.
WRAPPERS = {
	"simulation", "Universe::Tick", "worlds (driver)", "World::Tick", "ecs.systems", DRAWN_SPAN,
	"Renderer::RenderView", "execute graph", "submit", "jobs.helpers", "script-heartbeat", "pre-render",
	"render preparation",
}


class Failed(Exception):
	"""A run that gave no result, and why."""


# --- reading ------------------------------------------------------------------


def share(values: list[float], part: float) -> float:
	"""The value that `part` of the values do not exceed."""
	ordered = sorted(values)
	return ordered[min(len(ordered) - 1, int(len(ordered) * part))]


def spread_of(name: str, values: list[float]) -> dict[str, float]:
	return {
		f"{name}_mean": statistics.fmean(values), f"{name}_p50": share(values, 0.50),
		f"{name}_p95": share(values, 0.95), f"{name}_p99": share(values, 0.99),
	}


def read_report(path: Path, program: str) -> dict:
	try:
		report = json.loads(path.read_text(encoding="utf-8"))
	except (OSError, json.JSONDecodeError) as error:
		raise Failed(f"the {program} wrote no report: {error}") from error
	if report.get("schema") != REPORT_SCHEMA or report.get("program") != program:
		raise Failed(f"the {program}'s report is of schema {report.get('schema')}, not {REPORT_SCHEMA}")
	return report


def report_values(report: dict) -> dict[str, float]:
	"""The numbers of a report for each drawn frame of a client or each tick of a server."""
	frames, seconds = report["frames"], report["duration_seconds"]
	client = report["program"] == "client"
	each = "frame" if client else "tick"
	values = {f"{name}_per_{each}": total / frames for name, total in report["totals"].items() if name != "clients_admitted"}
	# A server that falls behind makes fewer ticks, and what it sends is still sent in a second.
	for name in ("net_sent_bytes", "net_sent_packets", "net_received_bytes", "net_received_packets"):
		if values.pop(f"{name}_per_{each}", None) is not None:
			values[f"{name}_per_second"] = report["totals"][name] / seconds
	values |= report["levels"]
	# A tag holds what is below it, so the steepest one is the whole of a leak.
	steady = [one["bytes_per_second"] for one in report["heap_growth"] if one["fit"] > 0.9]
	values["heap_growth_per_second"] = max(steady, default=0.0)
	values["gpu_wait_ms_mean"] = report["milliseconds"]["gpu_wait"]["mean"]
	if not client:
		values.pop("gpu_wait_ms_mean")
		values |= {f"tick_ms_{name}": ms for name, ms in report["milliseconds"]["frame"].items()}
		values["ticks_per_second"] = frames / seconds
	for name, row in report["milliseconds"].items():
		if name not in ("frame", "gpu_wait", "idle"):
			values[f"part_{name}_ms"] = row["mean"]
	return values


def read_timings(path: Path, first: int, frames: int) -> tuple[dict[str, float], list[tuple[str, float]], int]:
	"""The times of the frames that were measured, the dearest passes and how many frames were found."""
	try:
		with path.open(encoding="utf-8") as file:
			rows = [row for row in csv.DictReader(file) if row["cpu_ms"]]
	except (OSError, KeyError) as error:
		raise Failed(f"no frame timings: {error}") from error
	loading = [float(row["interval_ms"]) for row in rows if int(row["frame"]) < first and row["interval_ms"]]
	taken = [row for row in rows if first <= int(row["frame"]) < first + frames and row["interval_ms"]]
	if not taken:
		raise Failed("no frame was drawn")
	intervals = [float(row["interval_ms"]) for row in taken]
	gpu = [float(row["gpu_ms"]) for row in taken if row["gpu_ms"]]
	period = 1000.0 / RATE
	values = {
		"fps": 1000.0 * len(intervals) / sum(intervals),
		"longest_ms": max(intervals),
		# The same without what the frame stood ready and no core was free, which a busy machine adds.
		"longest_own_ms": max(float(row["interval_ms"]) - float(row.get("core_wait_ms") or 0.0) for row in taken),
		# Frames that were visibly late and not only a little over their share.
		"late_percent": 100.0 * sum(1 for each in intervals if each > period * 1.5) / len(intervals),
		**spread_of("cpu_ms", [float(row["cpu_ms"]) for row in taken]),
	}
	if loading:
		values["loading_longest_ms"] = max(loading)
	if gpu:
		values |= spread_of("gpu_ms", gpu)

	# A pass that is absent from a frame that was read cost that frame nothing.
	passes: dict[str, float] = {}
	pass_file = Path(f"{path}.passes.csv")
	if pass_file.is_file():
		with pass_file.open(encoding="utf-8") as file:
			for row in csv.DictReader(file):
				if first <= int(row["frame"]) < first + frames and row["gpu_ms"]:
					passes[row["pass"]] = passes.get(row["pass"], 0.0) + float(row["gpu_ms"])
	dearest = sorted(((name, ms / max(1, len(gpu))) for name, ms in passes.items()), key=lambda one: -one[1])
	return values, dearest, len(taken)


def read_spans(path: Path) -> tuple[list[tuple[str, float]], list[tuple[str, float]]]:
	"""The largest spans of a frame-graph snapshot for each drawn frame, and the ones with the longest single time.

	The snapshot counts every turn of the client's loop, and most turns only wait
	for the next frame. Times are inclusive, and spans that only hold others are
	left out.
	"""
	turns = 1
	readings: list[tuple[str, int, float, float]] = []
	inside = False
	text = path.read_text(encoding="utf-8", errors="replace") if path.is_file() else ""
	for line in text.splitlines():
		if match := WINDOW_ROW.match(line):
			turns = max(1, int(match["frames"]))
		elif line.startswith("span "):
			inside = True
		elif inside and not line.strip():
			break
		elif inside and (match := SPAN_ROW.match(line)):
			readings.append((match["name"].strip(), int(match["frames"]), float(match["mean"]), float(match["max"])))
	drawn = max(1, next((frames for name, frames, _, _ in readings if name == DRAWN_SPAN), turns))
	work = [one for one in readings if one[0] not in WRAPPERS and not one[0].startswith("gpu ")]
	steady = sorted(((name, mean * frames / drawn) for name, frames, mean, _ in work), key=lambda one: -one[1])
	spikes = sorted(((name, high) for name, _, _, high in work), key=lambda one: -one[1])
	return steady, spikes


def read_suite(text: str, suite: str) -> dict[str, float]:
	"""Nanoseconds of each row a benchmark binary printed, by the row's name."""
	values = {}
	for line in text.splitlines():
		cells = line.split("\t")
		if cells[0] == "bench" and len(cells) == 8 and cells[1] == suite:
			values[f"ns_{cells[7]}"] = float(cells[2])
	if not values:
		raise Failed("the suite printed no row")
	return values


def finite(values: dict[str, float]) -> dict[str, float]:
	bad = [name for name, value in values.items() if not math.isfinite(value)]
	if bad:
		raise Failed(f"{', '.join(bad)} is not a number")
	return values


# --- running ------------------------------------------------------------------


class Programs:
	"""The processes of one run. Leaving the block ends every one of them."""

	def __init__(self, folder: Path, entry: Entry, watch: Watch) -> None:
		self.folder, self.watch = folder, watch
		self.environment = {**os.environ, "SDL_AUDIODRIVER": "dummy", "SDL_AUDIO_DRIVER": "dummy"}
		if entry.kind == "suite":
			# The programs have `--headless`. A suite that opens a device would open a window.
			self.environment["SDL_VIDEO_DRIVER"] = "offscreen"
		self.environment |= entry.env
		self.running: dict[str, subprocess.Popen] = {}

	def __enter__(self) -> "Programs":
		return self

	def __exit__(self, *_: object) -> None:
		for process in self.running.values():
			if process.poll() is None:
				process.terminate()
		for process in self.running.values():
			try:
				process.wait(timeout=20)
			except subprocess.TimeoutExpired:
				process.kill()
				process.wait()

	def log(self, name: str) -> Path:
		return self.folder / f"{name}.log"

	def start(self, name: str, command: list[str], build: Path) -> subprocess.Popen:
		with self.log(name).open("w", encoding="utf-8") as output:
			process = subprocess.Popen(
				command, cwd=build, env=self.environment, stdout=output, stderr=subprocess.STDOUT,
				preexec_fn=lambda: os.nice(max(0, 10 - os.nice(0))),
			)
		self.running[name] = process
		self.watch.own.add(process.pid)
		return process

	def text(self, name: str) -> str:
		return self.log(name).read_text(encoding="utf-8", errors="replace")

	def end(self, name: str, limit: float) -> float:
		"""Waits for a program to end well and gives its largest resident size in bytes."""
		process = self.running[name]
		until = time.monotonic() + limit
		while True:
			pid, status, usage = os.wait4(process.pid, os.WNOHANG)
			if pid:
				process.returncode = os.waitstatus_to_exitcode(status)
				break
			for other, one in self.running.items():
				if other != name and one.poll() is not None:
					raise Failed(f"the {other} ended first, exit code {one.returncode}: {self.last(other)}")
			if time.monotonic() > until:
				raise Failed(f"the {name} ran too long and was stopped")
			time.sleep(0.2)
		del self.running[name]
		if process.returncode != 0:
			raise Failed(f"the {name} ended with exit code {process.returncode}: {self.last(name)}")
		return usage.ru_maxrss * (1 if os.uname().sysname == "Darwin" else 1024)

	def last(self, name: str) -> str:
		"""What a program said last that sounds like the reason."""
		lines = [line.strip() for line in self.text(name).splitlines() if line.strip()]
		errors = [line for line in lines if "error" in line.lower()]
		return (errors or lines or ["it said nothing"])[-1][-300:]

	def port(self) -> int:
		"""The port the server took, once it listens."""
		until = time.monotonic() + 60
		while time.monotonic() < until:
			if match := re.search(r"replication listening on \S*:(\d+) over", self.text("server")):
				return int(match[1])
			if self.running["server"].poll() is not None:
				raise Failed(f"the server ended before it listened: {self.last('server')}")
			time.sleep(0.1)
		raise Failed("the server did not listen within 60 seconds")


def measured(entry: Entry) -> int:
	return entry.seconds or MEASURED


def common(entry: Entry, assets: Path) -> list[str]:
	command = ["--script" if entry.scene.endswith(".luau") else "--game", str(assets / entry.scene)]
	for name, value in entry.flags.items():
		command += ["--flag", f"{name}={value}"]
	return command


def staged_client(entry: Entry, build: Path) -> list[str]:
	"""A client that draws an entry's scene without a window. What it writes and when it ends is for the caller to add."""
	assets = build / "assets/examples"
	command = [
		str(build / "client/client"), "--headless", "--entities", "0", "--frames", "1000000000", "--uncapped",
		"--max-fps", str(RATE), "--width", str(WIDTH), "--height", str(HEIGHT), *common(entry, assets),
	]
	if entry.pipeline:
		command += ["--render-pipeline", str(assets / entry.pipeline)]
	return command


def staged_server(entry: Entry, build: Path) -> list[str]:
	command = common(entry, build / "assets/examples")
	command[0] = "--game"
	return [str(build / "server/server"), *command]


def client_command(entry: Entry, build: Path, folder: Path) -> list[str]:
	return [
		*staged_client(entry, build), "--profile-seconds", str(measured(entry)), "--benchmark-warmup", str(WARMUP),
		"--benchmark-report", str(folder / "client.json"), "--frame-timings", str(folder / "timings.csv"),
		"--profile-snapshot", str(folder / "frame.txt"),
	]


def server_command(entry: Entry, build: Path, folder: Path) -> list[str]:
	return [
		*staged_server(entry, build), "--benchmark-seconds", str(measured(entry)), "--benchmark-warmup", str(WARMUP),
		"--benchmark-report", str(folder / "server.json"),
	]


def run(entry: Entry, build: Path, folder: Path) -> dict[str, object]:
	"""One run: its `values`, its `notes` and what the machine did. Raises `Failed`."""
	folder.mkdir(parents=True, exist_ok=True)
	for old in folder.iterdir():
		old.unlink()
	limit = WARMUP + measured(entry) + PATIENCE
	values: dict[str, float] = {}
	notes: dict[str, object] = {}
	with Watch() as watch, Programs(folder, entry, watch) as programs:
		if entry.kind == "suite":
			binary, suite = entry.scene.split(":", 1)
			started = time.monotonic()
			programs.start("suite", [
				str(build / "bench" / binary), "--suite", suite, "--samples", str(SAMPLES),
				"--warmup-samples", str(SAMPLES_BEFORE), *entry.args
			], build)
			programs.end("suite", 900)
			machine = watch.measured(started, time.monotonic())
			text = programs.text("suite")
			# What a suite says beside its rows is for reading and is not compared.
			own = [line for line in text.splitlines() if line.strip() and not line.startswith(("bench\t", "# mono bench"))]
			if own:
				notes["report"] = f"{len(own)} lines in {programs.log('suite')}"
			return {"values": finite(read_suite(text, suite)), "notes": notes, "machine": machine}

		if entry.kind != "demo":
			command = server_command(entry, build, folder)
			if entry.kind == "link":
				command += ["--listen", "0", "--transport", "datagram", "--benchmark-wait-for-client"]
			programs.start("server", [*command, *(entry.args if entry.kind == "server" else [])], build)
		if entry.kind != "server":
			command = [*client_command(entry, build, folder), *entry.args]
			if entry.kind == "link":
				command += ["--connect", f"127.0.0.1:{programs.port()}", "--benchmark-wait-for-join"]
			programs.start("client", command, build)
		first = "server" if entry.kind == "server" else "client"
		resident = {first: programs.end(first, limit)}
		ended = time.monotonic()
		if entry.kind == "link":
			resident["server"] = programs.end("server", 60)
		machine = watch.measured(ended - measured(entry), ended)

	if "client" in resident:
		report = read_report(folder / "client.json", "client")
		values |= report_values(report)
		times, passes, found = read_timings(folder / "timings.csv", report["first_frame"], report["frames"])
		if abs(found - report["frames"]) > 1:
			raise Failed(f"{report['frames']} frames in the report and {found} in the timings")
		values |= times
		spans, spikes = read_spans(folder / "frame.txt")
		notes |= note(report) | {"passes": passes[:8], "spans": spans[:12], "spikes": spikes[:5]}
	if "server" in resident:
		report = read_report(folder / "server.json", "server")
		told = report_values(report)
		if "client" in resident:
			values |= {f"server_{name}": value for name, value in told.items()}
			notes["server"] = note(report)
		else:
			values |= told
			notes |= note(report)
	for name, size in resident.items():
		values["process_peak_bytes" if len(resident) == 1 or name == "client" else "server_process_peak_bytes"] = size
	return {"values": finite(values), "notes": notes, "machine": machine}


def note(report: dict) -> dict[str, object]:
	"""The lists of a report, and what it lost."""
	lost = {name: count for name, count in report["dropped"].items() if count}
	kept = {name: report[name][:8] for name in ("traffic", "heap_live", "heap_churn", "heap_growth")}
	# A program from before the update profiler writes none.
	idle = [one for one in report.get("updates", []) if one["verdict"] != "none"]
	kept |= {"updates": idle[:8], "update_frames": report.get("update_frames", 0)}
	return kept | {"counters": report["counters"], "dropped": lost, "frames": report["frames"], "turns": report["turns"]}


def stop_on_signal() -> None:
	"""Lets a session that is ended from outside end its programs as Ctrl+C does."""
	signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
