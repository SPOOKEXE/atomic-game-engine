#!/usr/bin/env python3
"""Says how close each demo comes to 240 frames a second, and what costs the most where it does not.

Runs the demos one after another in the release client: no window, 2560x1440,
`--max-fps 240`, seen from each demo's own camera or flight. The first seconds
are left out and the last ones are measured. `Empty` runs first and last and
shows what the cap itself reaches here.

It is a report about this machine and never a gate: a slow demo leaves the exit
code at 0. A run is void when another program used the graphics card or the
processors while it was measured; it is tried once more and then left void.
Each result is kept as soon as it is there, so a stopped report goes on where it
stopped when it is started again with the same build and settings.

    scripts/demos/demo-frame-rates.py                    the main list, best first
    scripts/demos/demo-frame-rates.py --only 'Island'    the demos whose name matches
    scripts/demos/demo-frame-rates.py --minutes 5        starts no further demo after five minutes
    scripts/demos/demo-frame-rates.py --heavy            the Stress and PbrTexture demos, made to be too much
    scripts/demos/demo-frame-rates.py --report-only      the table of what is there, nothing is run
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import statistics
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[2]

# The order is the order of worth: a short window measures the first ones.
MAIN_DEMOS = """
Island Terrain MixedForest ForestVillage StreamedTown Water Mirrors-4-worlds WormholeHub Effects LightingStress
PaintedMeadow VegetationClimates BlockValley TownCadence Environment Weather WaterRipples RainYard Planet
RayTracedCourtyard Materials ShaderGallery RenderFeaturesDemo RenderGraphStation Mirrors-1-world RecursionHall
SecurityCameras ViewModes BenchmarkSkyGrid SkyGrid MeshGrid Portals-1-world NonEuclidean Tunnels Hallway
CrossWorldSeam WormholeFlythrough WormholeLab WormholeDoors WormholeLight WormholeBalls BlackHoleSimulator
Particles Magic Decals Demolition Rubble Cloth SoftBodies MotionMatching CrowdStress DrivingRange Workshop
Interface InterfaceEffects UiLab
""".split()
HEAVY_DEMOS = """
StressMirrors StressParticles StressPhysics StressChurn StressScripts
PbrTextureInstanceStress PbrTextureUniqueStress
""".split()
EMPTY = "Empty"

# Demos whose own script moves the camera. The others look from one place.
FLIGHTS = {"BenchmarkSkyGrid", "Magic", "Planet", "Portals-1-world", "WormholeFlythrough"}
# Demos that are made for a frame of their own.
PIPELINES = {
	"RenderFeaturesDemo": "RenderFeatures.pipeline",
	"RenderGraphStation": "RenderGraphStation.pipeline",
	"RecursionHall": "RecursionHall.pipeline",
}

# Programs that belong to the desktop. Their share is counted, but a browser that
# scrolls is let through up to the higher limit.
DESKTOP = ("Xorg", "Xwayland", "kwin", "plasma", "gnome-shell", "xdg-")

# Spans that only hold other spans: the work inside them is what can be made faster.
WRAPPERS = {
	"Renderer::Render views", "Renderer::RenderView", "execute graph", "submit", "jobs.helpers",
	"script-heartbeat", "pre-render", "render preparation",
}
DRAWN_SPAN = "Renderer::Render views"


def load_profiler():
	"""The span reader of the demo profiler beside this file, whose name no import can spell."""
	path = Path(__file__).with_name("profile-demos.py")
	spec = importlib.util.spec_from_file_location("profile_demos", path)
	assert spec is not None and spec.loader is not None
	module = importlib.util.module_from_spec(spec)
	spec.loader.exec_module(module)
	return module


PROFILER = load_profiler()


# --- reading one run ----------------------------------------------------------


def share(values: list[float], part: float) -> float:
	"""The value that `part` of the sorted values do not exceed."""
	ordered = sorted(values)
	return ordered[min(len(ordered) - 1, int(len(ordered) * part))] if ordered else 0.0


def read_timings(path: Path, seconds: float, cap: int) -> dict[str, object]:
	"""Reads the last `seconds` of a timings file and of the pass file beside it."""
	with path.open(encoding="utf-8") as file:
		rows = [row for row in csv.DictReader(file) if row["interval_ms"] and row["cpu_ms"]]
	first, held = len(rows), 0.0
	while first > 0 and held < seconds * 1000.0:
		first -= 1
		held += float(rows[first]["interval_ms"])
	taken = rows[first:]
	if not taken or held <= 0.0:
		raise ValueError("no frame was drawn")
	intervals = [float(row["interval_ms"]) for row in taken]
	cpu = [float(row["cpu_ms"]) for row in taken]
	gpu = [float(row["gpu_ms"]) for row in taken if row["gpu_ms"]]
	slowest = sorted(intervals, reverse=True)[: max(1, len(intervals) // 100)]
	period = 1000.0 / cap

	# A pass that is absent from a frame that was read cost that frame nothing.
	passes: dict[str, float] = {}
	begin = int(taken[0]["frame"])
	pass_file = Path(f"{path}.passes.csv")
	if pass_file.is_file():
		with pass_file.open(encoding="utf-8") as file:
			for row in csv.DictReader(file):
				if int(row["frame"]) >= begin and row["gpu_ms"]:
					passes[row["pass"]] = passes.get(row["pass"], 0.0) + float(row["gpu_ms"])
	return {
		"warm_seconds": sum(float(row["interval_ms"]) for row in rows[:first]) / 1000.0,
		"seconds": held / 1000.0,
		"frames": len(taken),
		"fps": 1000.0 * len(taken) / held,
		"fps_low": 1000.0 / statistics.fmean(slowest),
		"longest_ms": max(intervals),
		# Frames that were visibly late and not only a little over their share.
		"missed": sum(1 for each in intervals if each > period * 1.5) / len(intervals),
		"cpu_ms": statistics.fmean(cpu),
		"cpu_p99_ms": share(cpu, 0.99),
		"gpu_ms": statistics.fmean(gpu) if gpu else None,
		"gpu_p99_ms": share(gpu, 0.99) if gpu else None,
		"passes": sorted(((name, ms / max(1, len(gpu))) for name, ms in passes.items()), key=lambda one: -one[1])[:3],
	}


def read_parts(path: Path, top: int = 3) -> dict[str, object]:
	"""The largest processor parts of a frame-graph snapshot, which holds at most the last five seconds.

	The snapshot counts every turn of the client's loop, and most turns only wait
	for the next frame. So a part is given for each frame that was drawn. Times
	are inclusive, and the spans that only hold others are left out.
	"""
	turns = 1
	readings: list[tuple[str, int, float, float]] = []
	inside = False
	for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
		if match := PROFILER.WINDOW_ROW.match(line):
			turns = max(1, int(match["frames"]))
		elif line.startswith("span "):
			inside = True
		elif inside and not line.strip():
			break
		elif inside and (match := PROFILER.SPAN_ROW.match(line)):
			cells = line.rsplit(None, 5)
			readings.append((match["name"].strip(), int(match["frames"]), float(match["mean"]), float(cells[4])))
	drawn = next((frames for name, frames, _, _ in readings if name == DRAWN_SPAN), turns)
	work = [
		one for one in readings
		if one[0] not in WRAPPERS and one[0] not in PROFILER.CONTAINER_SPANS and not one[0].startswith("gpu ")
	]
	steady = sorted(((name, mean * frames / max(1, drawn)) for name, frames, mean, _ in work), key=lambda one: -one[1])
	spikes = sorted(((name, high) for name, _, _, high in work), key=lambda one: -one[1])
	return {"parts": steady[:top], "spikes": spikes[:top]}


def judge(run: dict[str, object], line: float, cap: int) -> str:
	"""What to make faster, or nothing for a demo that holds the rate.

	A card at a low load clocks itself down and its times grow, so times are only
	read as a cause when the rate was missed.
	"""
	if run["fps"] >= line:
		return ""
	period = 1000.0 / cap
	named = lambda rows: ", ".join(f"{name} {ms:.2f} ms" for name, ms in rows) or "nothing named"
	if (run["gpu_ms"] or 0.0) > period:
		return f"graphics card: {named(run['passes'])}"
	if run["cpu_ms"] > period:
		return f"processor: {named(run['parts'])}"
	if run["cpu_p99_ms"] > period:
		return f"processor in some frames: {named(run['spikes'])}"
	if (run["gpu_p99_ms"] or 0.0) > period:
		return f"graphics card in some frames: {named(run['passes'])}"
	return "waits: neither the card nor the processor needs the whole time of a frame"


# --- the machine --------------------------------------------------------------


def process_ticks(pid: int) -> int:
	"""Processor time of a process and its threads, in clock ticks. Zero when it is gone."""
	try:
		fields = Path(f"/proc/{pid}/stat").read_text(encoding="utf-8").rsplit(")", 1)[1].split()
		return int(fields[11]) + int(fields[12])
	except (OSError, IndexError, ValueError):
		return 0


def busy_ticks() -> int:
	"""Processor time of the whole machine that was not idle, in clock ticks. Zero without /proc."""
	try:
		cells = [int(one) for one in Path("/proc/stat").read_text(encoding="utf-8").splitlines()[0].split()[1:]]
		return sum(cells[:3]) + sum(cells[5:8])
	except (OSError, IndexError, ValueError):
		return 0


def ask_card(fields: str) -> list[str]:
	"""One line of nvidia-smi as a list, empty on another card."""
	try:
		answer = subprocess.run(
			["nvidia-smi", f"--query-gpu={fields}", "--format=csv,noheader,nounits"],
			capture_output=True, text=True, timeout=10,
		)
	except (OSError, subprocess.TimeoutExpired):
		return []
	return [cell.strip() for cell in answer.stdout.splitlines()[0].split(",")] if answer.stdout.strip() else []


def read_users(text: str, own: set[int]) -> dict[str, int]:
	"""The share of the card each program but ours had, from one answer of `nvidia-smi pmon -s u`."""
	users: dict[str, int] = {}
	for row in text.splitlines():
		cells = row.split()
		if row.startswith("#") or len(cells) < 5 or not cells[1].isdigit() or not cells[3].isdigit():
			continue
		if int(cells[1]) not in own:
			users[cells[-1]] = users.get(cells[-1], 0) + int(cells[3])
	return users


class Watch(threading.Thread):
	"""Looks at the machine once a second while one client runs."""

	def __init__(self, pid: int):
		super().__init__(daemon=True)
		self.pid = pid
		self.stop = threading.Event()
		self.samples: list[dict[str, object]] = []

	def run(self) -> None:
		tick = os.sysconf("SC_CLK_TCK")
		before = (time.monotonic(), busy_ticks(), process_ticks(self.pid))
		while not self.stop.wait(1.0):
			card = ask_card("clocks.gr,clocks.mem,temperature.gpu,utilization.gpu,power.draw,pstate")
			users: dict[str, int] | None = None
			if card:
				try:
					users = read_users(
						subprocess.run(
							["nvidia-smi", "pmon", "-c", "1", "-s", "u"], capture_output=True, text=True, timeout=10
						).stdout,
						{self.pid},
					)
				except (OSError, subprocess.TimeoutExpired):
					users = None
			now = (time.monotonic(), busy_ticks(), process_ticks(self.pid))
			passed = (now[0] - before[0]) * tick
			own = (now[2] - before[2]) / passed
			self.samples.append(
				{
					"at": now[0], "card": card, "users": users,
					"own_cores": max(0.0, own), "other_cores": max(0.0, (now[1] - before[1]) / passed - own),
				}
			)
			before = now

	def measured(self, seconds: float, ended: float) -> dict[str, object]:
		"""What the samples of the last `seconds` before `ended` say."""
		taken = [one for one in self.samples if ended - seconds <= one["at"] <= ended]
		cards = [one["card"] for one in taken if len(one["card"]) == 6]

		def middle(index: int) -> float | None:
			numbers = [float(card[index]) for card in cards if re.fullmatch(r"[0-9.]+", card[index])]
			return statistics.median(numbers) if numbers else None

		highest: dict[str, int] = {}
		for one in taken:
			for name, load in (one["users"] or {}).items():
				highest[name] = max(highest.get(name, 0), load)
		return {
			"samples": len(taken),
			"clock_mhz": middle(0), "memory_mhz": middle(1), "celsius": middle(2),
			"card_load": middle(3), "watts": middle(4), "state": cards[-1][5] if cards else "",
			"users": highest, "users_seen": any(one["users"] is not None for one in taken),
			"own_cores": statistics.fmean([one["own_cores"] for one in taken]) if taken else 0.0,
			"other_cores": statistics.fmean([one["other_cores"] for one in taken]) if taken else 0.0,
		}


def void_reason(machine: dict[str, object], card_limit: int, desktop_limit: int, core_limit: float) -> str:
	"""Why a run does not count, or nothing."""
	for name, load in sorted(machine["users"].items(), key=lambda one: -one[1]):
		if load >= (desktop_limit if any(word in name for word in DESKTOP) else card_limit):
			return f"{name} used {load} % of the card"
	if machine["other_cores"] > core_limit:
		return f"other programs used {machine['other_cores']:.1f} cores"
	return ""


# --- running ------------------------------------------------------------------


def command_for(client: Path, demo: Path, folder: Path, args: argparse.Namespace, seconds: float) -> list[str]:
	command = PROFILER.client_command(client, "script", demo, args.width, args.height, args.max_fps, seconds)
	command += ["--profile-snapshot", str(folder / "frame.txt"), "--frame-timings", str(folder / "timings.csv")]
	if demo.stem in PIPELINES:
		command += ["--render-pipeline", str(demo.parents[1] / "pipelines" / PIPELINES[demo.stem])]
	return command


def run_client(command: list[str], log: Path, limit: float) -> tuple[int, Watch, float]:
	"""Runs one client to its end and never longer than `limit`, with the machine watched beside it."""
	environment = {**os.environ, "SDL_AUDIODRIVER": "dummy", "SDL_AUDIO_DRIVER": "dummy"}
	with log.open("w", encoding="utf-8") as output:
		process = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=output, stderr=subprocess.STDOUT)
		watch = Watch(process.pid)
		watch.start()
		try:
			code = process.wait(timeout=limit)
		except subprocess.TimeoutExpired:
			process.kill()
			process.wait()
			code = -signal.SIGKILL
		except BaseException:
			process.terminate()
			try:
				process.wait(timeout=20)
			except subprocess.TimeoutExpired:
				process.kill()
				process.wait()
			raise
		finally:
			ended = time.monotonic()
			watch.stop.set()
	watch.join(timeout=30)
	return code, watch, ended


def measure(client: Path, demo: Path, folder: Path, args: argparse.Namespace) -> dict[str, object]:
	"""One demo, with a second try when it loaded for too long or something else used the machine."""
	folder.mkdir(parents=True, exist_ok=True)
	camera = demo.parent / "client/DemoCameras" / f"{demo.stem}.client.luau"
	seen = "flight" if demo.stem in FLIGHTS else "own camera" if camera.is_file() else "engine camera"
	run: dict[str, object] = {"demo": demo.stem, "camera": seen}
	seconds = args.warmup + args.seconds
	for attempt in range(1, args.tries + 1):
		for old in ("timings.csv", "timings.csv.passes.csv", "frame.txt"):
			(folder / old).unlink(missing_ok=True)
		code, watch, ended = run_client(
			command_for(client, demo, folder, args, seconds), folder / "client.log", seconds + 180.0
		)
		run = {"demo": demo.stem, "camera": seen, "attempt": attempt}
		if code != 0:
			return {**run, "failed": "ran too long and was stopped" if code == -signal.SIGKILL else f"exit code {code}"}
		try:
			run |= read_timings(folder / "timings.csv", args.seconds, args.max_fps)
			run |= read_parts(folder / "frame.txt")
		except (OSError, KeyError, ValueError) as error:
			return {**run, "failed": f"no reading: {error}"}
		run["machine"] = watch.measured(args.seconds, ended)
		run["void"] = void_reason(run["machine"], args.card_limit, args.desktop_limit, args.core_limit)
		short = args.warmup - run["warm_seconds"]
		if not run["void"] and short <= args.warmup * 0.5:
			break
		seconds += max(0.0, short)
	return run


def compare_instruments(client: Path, scripts: Path, folder: Path, args: argparse.Namespace) -> int:
	"""Runs two demos with and without the timings and the frame graph, and prints rate and processor use of both."""
	for name in (EMPTY, "Island"):
		for bare in (False, True):
			place = folder / f"instruments-{name}"
			place.mkdir(parents=True, exist_ok=True)
			command = command_for(client, scripts / f"{name}.luau", place, args, args.warmup + args.seconds)
			if bare:
				for flag in ("--profile-snapshot", "--frame-timings"):
					at = command.index(flag)
					del command[at : at + 2]
			log = place / f"{'bare' if bare else 'measured'}.log"
			code, watch, ended = run_client(command, log, args.warmup + args.seconds + 180.0)
			said = re.search(r"([0-9.]+) avg", log.read_text(encoding="utf-8", errors="replace"))
			machine = watch.measured(args.seconds, ended)
			print(
				f"{name}, {'without' if bare else 'with'} instruments: exit {code}, {said[1] if said else '-'} fps over the "
				f"whole run, {machine['own_cores']:.2f} cores, card load {number(machine['card_load'], '.0f')} % at "
				f"{number(machine['clock_mhz'], '.0f')} MHz, others {machine['other_cores']:.1f} cores", flush=True,
			)
	return 0


# --- the report ---------------------------------------------------------------


def number(value: object, form: str = ".2f") -> str:
	return "-" if value is None else format(value, form)


def table(results: list[dict[str, object]]) -> list[str]:
	rows = [
		"| demo | view | fps | slowest 1 % | longest ms | late frames | GPU ms (99 %) | CPU ms (99 %) "
		"| card MHz, load | other cores | dearest passes, ms | largest CPU parts, ms |",
		"|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|",
	]
	listed = lambda pairs: ", ".join(f"{name} {ms:.2f}" for name, ms in pairs)
	for run in results:
		if "failed" in run:
			rows.append(f"| {run['demo']} | {run['camera']} | FAILED: {run['failed']} | | | | | | | | | |")
			continue
		machine = run["machine"]
		rate = f"{run['fps']:.1f}" + (" VOID" if run["void"] else "")
		rows.append(
			f"| {run['demo']} | {run['camera']} | {rate} | {run['fps_low']:.1f} | {run['longest_ms']:.2f} "
			f"| {100.0 * run['missed']:.1f} % | {number(run['gpu_ms'])} ({number(run['gpu_p99_ms'])}) "
			f"| {run['cpu_ms']:.2f} ({run['cpu_p99_ms']:.2f}) "
			f"| {number(machine['clock_mhz'], '.0f')}, {number(machine['card_load'], '.0f')} % "
			f"| {machine['other_cores']:.1f} | {listed(run['passes'])} | {listed(run['parts'])} |"
		)
	return rows


def line_of(results: list[dict[str, object]], wanted: float) -> tuple[float, str]:
	"""The rate below which a demo is a finding: never above what a world with nothing in it reaches."""
	empty = [run["fps"] for run in results if run["demo"].startswith(EMPTY) and "failed" not in run and not run["void"]]
	if not empty:
		return wanted, f"{wanted:g} (no good run of {EMPTY}, so the cap itself is not checked)"
	reached = min(empty)
	if reached - 1.0 < wanted:
		return reached - 1.0, f"{reached - 1.0:.1f}, since {EMPTY} itself reaches only {reached:.1f}"
	return wanted, f"{wanted:g} ({EMPTY} reaches {reached:.1f})"


def report(results: list[dict[str, object]], about: dict[str, object], args: argparse.Namespace) -> str:
	line, said = line_of(results, args.line)
	heavy = [run for run in results if run["demo"] in HEAVY_DEMOS]
	main_list = [run for run in results if run["demo"] not in HEAVY_DEMOS]
	good = [run for run in results if "failed" not in run and not run["void"]]
	out = ["# Demo frame rates", ""]
	out += [f"- {name}: {value}" for name, value in about.items()]
	out += [
		f"- line for a finding: {said}",
		"- late frames: those that came more than half a frame's time late",
		"- CPU parts: per drawn frame, inclusive, over the last five seconds; CPU ms has the waits for the card in it",
		"- a card at a low load clocks down and its times grow, so read them with the clock beside them",
	]
	if any(not run["machine"]["users_seen"] for run in good):
		out.append("- other programs on the card could not be seen here, so no run is void for them")
	out += ["", *table(main_list)]
	if heavy:
		out += ["", "## Demos made to be too much", "", *table(heavy)]
	slow = sorted((run for run in good if run["fps"] < line and run["demo"] not in HEAVY_DEMOS), key=lambda run: run["fps"])
	out += ["", f"## Below the line: {len(slow)}", ""]
	out += [f"{at}. {run['demo']} {run['fps']:.1f}: {judge(run, line, args.max_fps)}" for at, run in enumerate(slow, 1)]
	bad = [run for run in results if "failed" in run or run["void"]]
	if bad:
		out += ["", f"## Without a result: {len(bad)}", ""]
		out += [f"- {run['demo']}: {run.get('failed') or run['void']}" for run in bad]
	return "\n".join(out) + "\n"


def write_csv(path: Path, results: list[dict[str, object]]) -> None:
	names = ["demo", "camera", "fps", "fps_low", "longest_ms", "missed", "gpu_ms", "gpu_p99_ms", "cpu_ms", "cpu_p99_ms"]
	with path.open("w", encoding="utf-8", newline="") as file:
		writer = csv.writer(file)
		writer.writerow([*names, "clock_mhz", "card_load", "other_cores", "void", "failed"])
		for run in results:
			machine = run.get("machine", {})
			writer.writerow(
				[run.get(name, "") for name in names]
				+ [machine.get(name, "") for name in ("clock_mhz", "card_load", "other_cores")]
				+ [run.get("void", ""), run.get("failed", "")]
			)


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--build", default=".cache/build/release")
	parser.add_argument("--out", default=".cache/demo-frame-rates")
	parser.add_argument("--only", help="one demo by its name, or a regular expression on the names; any staged demo will do")
	parser.add_argument("--heavy", action="store_true", help="the demos made to be too much, and only them")
	parser.add_argument("--warmup", type=float, default=10.0)
	parser.add_argument("--seconds", type=float, default=10.0, help="seconds that are measured")
	parser.add_argument("--minutes", type=float, default=0.0, help="start no further demo after this many minutes")
	parser.add_argument("--width", type=int, default=2560)
	parser.add_argument("--height", type=int, default=1440)
	parser.add_argument("--max-fps", type=int, default=240)
	parser.add_argument("--line", type=float, default=238.0, help="a rate below this is a finding")
	parser.add_argument("--card-limit", type=int, default=5, help="percent of the card another program may use")
	parser.add_argument("--desktop-limit", type=int, default=25, help="the same for the programs that draw the desktop")
	parser.add_argument("--core-limit", type=float, default=3.0, help="processor cores other programs may use")
	parser.add_argument("--tries", type=int, default=2, help="how often a void run is measured before it stays void")
	parser.add_argument("--again", action="store_true", help="measure again what already has a result")
	parser.add_argument("--instruments", action="store_true", help="only say what the timings and the frame graph cost")
	parser.add_argument("--report-only", action="store_true", help="only write the report of the results that are there")
	args = parser.parse_args()
	if args.max_fps < 1 or args.tries < 1 or args.seconds <= 0 or args.warmup < 0:
		parser.error("the cap, the tries and the seconds must be above zero")

	build = (ROOT / args.build).resolve()
	client = build / "client/client"
	scripts = build / "assets/examples/scripts"
	if not client.is_file():
		print(f"no client at {client}; build the release preset first", file=sys.stderr)
		return 2
	names = HEAVY_DEMOS if args.heavy else MAIN_DEMOS
	if args.only:
		staged = {path.stem for path in scripts.glob("*.luau")} - {EMPTY}
		known = [name for name in dict.fromkeys(MAIN_DEMOS + HEAVY_DEMOS + sorted(staged)) if name in staged]
		names = [args.only] if args.only in staged else [name for name in known if re.search(args.only, name)]
		if not names:
			parser.error(f"no staged demo matches {args.only!r}")

	# Results of another build or other settings are not mixed in.
	with client.open("rb") as file:
		program = hashlib.file_digest(file, "sha256").hexdigest()[:12]
	setting = f"{program}-{args.width}x{args.height}-{args.max_fps}-{args.warmup:g}+{args.seconds:g}"
	folder = (ROOT / args.out).resolve() / setting
	folder.mkdir(parents=True, exist_ok=True)
	card = ask_card("name,driver_version")
	commit = subprocess.run(["git", "describe", "--always", "--dirty"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
	about = {
		"card": f"{card[0]}, driver {card[1]}" if len(card) == 2 else "unknown (nvidia-smi gave no answer)",
		"program": f"{build.name} build {program}, tree at {commit}",
		"settings": f"{args.width}x{args.height}, cap {args.max_fps}, {args.warmup:g} s left out, {args.seconds:g} s measured, no window",
	}

	started = time.monotonic()
	stopped = ""
	runs = [f"{EMPTY}-first", *names, f"{EMPTY}-last"]
	if args.instruments:
		return compare_instruments(client, scripts, folder, args)
	# A lane or a window that ends this report stops the client with it, and what is done stays.
	signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))
	try:
		for name in [] if args.report_only else runs:
			demo = scripts / f"{name.removesuffix('-first').removesuffix('-last') if name.startswith(EMPTY) else name}.luau"
			kept = folder / name / "result.json"
			# The cap is checked in every session, since the machine is another one an hour later.
			if kept.is_file() and not args.again and not name.startswith(EMPTY):
				old = json.loads(kept.read_text(encoding="utf-8"))
				if "failed" not in old and not old["void"]:
					continue
			if args.minutes and time.monotonic() - started > args.minutes * 60.0 and name != runs[-1]:
				stopped = "the time given is over; start it again to go on"
				continue
			if not demo.is_file():
				run: dict[str, object] = {"demo": name, "camera": "-", "failed": f"{demo.name} is not staged"}
			else:
				run = {**measure(client, demo, folder / name, args), "demo": name}
			kept.parent.mkdir(parents=True, exist_ok=True)
			kept.write_text(json.dumps(run, indent=1) + "\n", encoding="utf-8")
			said = run.get("failed") or f"{run['fps']:.1f} fps, longest {run['longest_ms']:.1f} ms" + (f", VOID: {run['void']}" if run["void"] else "")
			print(f"{name}: {said}", flush=True)
	except KeyboardInterrupt:
		stopped = "stopped by hand; start it again to go on"

	order = {name: at for at, name in enumerate([f"{EMPTY}-first", *MAIN_DEMOS, *HEAVY_DEMOS, f"{EMPTY}-last"])}
	found = [json.loads(path.read_text(encoding="utf-8")) for path in folder.glob("*/result.json")]
	found.sort(key=lambda run: (order.get(run["demo"], len(order)), run["demo"]))
	if not found:
		print("no results")
		return 0
	text = report(found, about, args)
	(folder / "report.md").write_text(text, encoding="utf-8")
	write_csv(folder / "report.csv", found)
	print(f"\n{text}\n{folder / 'report.md'}")
	if stopped:
		print(stopped)
	return 0


if __name__ == "__main__":
	sys.exit(main())
