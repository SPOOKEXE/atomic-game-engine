#!/usr/bin/env python3
"""Checks of the demo frame rate report on made-up files. No client and no graphics card."""

from __future__ import annotations

import argparse
import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = spec_from_file_location("demo_frame_rates", ROOT / "scripts" / "demos" / "demo-frame-rates.py")
if SPEC is None or SPEC.loader is None:
	raise RuntimeError("could not load scripts/demos/demo-frame-rates.py")
MODULE = module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

SNAPSHOT = """atomic frame graph snapshot
window   400 frames over 5.000 s (bounds: 5.0 s, 20000 frames)
frame ms mean 1.351  max 6.587  p99 4.399  p50 1.062
idle ms  mean 0.838  p99 1.060  p50 1.054   (waiting; the span rows below are busy time)

per span, worst reading in a frame. sorted by max.
span                                frames     mean      p50      p99      max
Renderer::Render views                 100    1.720    1.711    2.294    3.867
simulation                             400    0.056    0.001    1.079    3.654
draw slots                             100    0.500    0.236    0.600    2.202
script tasks                            20    2.000    0.002    3.500    4.704
binding.luau.__index                   200    0.600    0.021    1.199    1.409
gpu shadow                             100    9.000    9.000    9.000    9.000

worst 1 frames, and the biggest spans in each
"""


def write_timings(folder: Path, rows: list[tuple[float, float, float | None]], passes: dict[int, dict[str, float]]) -> Path:
	path = folder / "timings.csv"
	lines = ["frame,interval_ms,cpu_ms,gpu_ms", "0,,30.0,"]
	lines += [f"{at},{gap},{cpu},{'' if gpu is None else gpu}" for at, (gap, cpu, gpu) in enumerate(rows, 1)]
	path.write_text("\n".join(lines) + "\n", encoding="utf-8")
	each = [f"{frame},{name},{ms}" for frame, named in passes.items() for name, ms in named.items()]
	Path(f"{path}.passes.csv").write_text("\n".join(["frame,pass,gpu_ms", *each]) + "\n", encoding="utf-8")
	return path


def made_run(demo: str, fps: float, **changes: object) -> dict[str, object]:
	machine = {
		"users": {}, "users_seen": True, "other_cores": 0.4, "own_cores": 1.0, "clock_mhz": 900.0, "card_load": 40.0,
	}
	return {
		"demo": demo, "camera": "own camera", "fps": fps, "fps_low": fps / 2, "longest_ms": 9.0, "missed": 0.02,
		"cpu_ms": 1.0, "cpu_p99_ms": 2.0, "gpu_ms": 1.0, "gpu_p99_ms": 2.0, "passes": [["shadow", 0.7]],
		"parts": [["draw slots", 0.5]], "spikes": [["script tasks", 4.7]], "void": "", "machine": machine, **changes,
	}


class Reading(unittest.TestCase):
	def test_only_the_last_seconds_count(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			# One slow second of loading, then 200 frames of 5 ms of which one took 25.
			rows = [(100.0, 90.0, 50.0)] * 10 + [(5.0, 2.0, None)] * 99 + [(25.0, 20.0, 4.0)] + [(5.0, 2.0, 2.0)] * 100
			path = write_timings(Path(folder), rows, {5: {"shadow": 40.0}, 110: {"shadow": 3.0}, 111: {"shadow": 1.0, "sky": 1.0}})
			run = MODULE.read_timings(path, 1.02, 240)
			self.assertEqual(run["frames"], 200)
			self.assertAlmostEqual(run["fps"], 200 / 1.02, places=6)
			self.assertAlmostEqual(run["warm_seconds"], 1.0, places=6)
			self.assertEqual(run["longest_ms"], 25.0)
			# The slowest 1 % are two frames: 25 ms and 5 ms.
			self.assertAlmostEqual(run["fps_low"], 1000 / 15, places=6)
			self.assertAlmostEqual(run["missed"], 1 / 200)
			# 101 frames have a card time. The loading's 40 ms of shadow is not among the passes.
			self.assertAlmostEqual(run["gpu_ms"], (4.0 + 200.0) / 101, places=6)
			self.assertEqual([name for name, _ in run["passes"]], ["shadow", "sky"])
			self.assertAlmostEqual(run["passes"][0][1], 4.0 / 101, places=6)

	def test_a_file_without_frames_is_refused(self) -> None:
		with tempfile.TemporaryDirectory() as folder, self.assertRaises(ValueError):
			MODULE.read_timings(write_timings(Path(folder), [], {}), 1.0, 240)

	def test_parts_are_for_each_drawn_frame(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "frame.txt"
			path.write_text(SNAPSHOT, encoding="utf-8")
			parts = MODULE.read_parts(path)
		# 200 readings of 0.6 ms over 100 drawn frames. Wrappers and the card's own rows are left out.
		self.assertEqual([name for name, _ in parts["parts"]], ["binding.luau.__index", "draw slots", "script tasks"])
		self.assertAlmostEqual(parts["parts"][0][1], 1.2)
		self.assertEqual(parts["spikes"][0], ("script tasks", 3.5))


class Judging(unittest.TestCase):
	def test_a_cause_is_only_named_below_the_line(self) -> None:
		self.assertEqual(MODULE.judge(made_run("Island", 239.0, gpu_ms=9.0), 238.0, 240), "")
		for changes, cause in (
			({"gpu_ms": 9.0}, "graphics card: shadow 0.70 ms"),
			({"cpu_ms": 9.0}, "processor: draw slots 0.50 ms"),
			({"cpu_p99_ms": 9.0}, "processor in some frames: script tasks 4.70 ms"),
			({"gpu_p99_ms": 9.0}, "graphics card in some frames: shadow 0.70 ms"),
			({"gpu_ms": None, "gpu_p99_ms": None}, "waits"),
		):
			with self.subTest(cause):
				self.assertTrue(MODULE.judge(made_run("Island", 180.0, **changes), 238.0, 240).startswith(cause))

	def test_other_programs_void_a_run(self) -> None:
		text = "# gpu pid type sm mem enc dec jpg ofa command\n0 7 G 9 3 - - - - firefox\n0 8 C+G 20 6 - - - - kwin_wayland\n0 9 G 90 6 - - - - client\n0 10 G - - - - - - steam\n"
		users = MODULE.read_users(text, {9})
		self.assertEqual(users, {"firefox": 9, "kwin_wayland": 20})
		self.assertEqual(MODULE.void_reason({"users": users, "other_cores": 0.0}, 5, 25, 3.0), "firefox used 9 % of the card")
		self.assertEqual(MODULE.void_reason({"users": {"kwin_wayland": 20}, "other_cores": 0.0}, 5, 25, 3.0), "")
		self.assertIn("4.5 cores", MODULE.void_reason({"users": {}, "other_cores": 4.5}, 5, 25, 3.0))

	def test_the_line_follows_what_the_cap_reaches(self) -> None:
		self.assertEqual(MODULE.line_of([made_run("Empty-first", 239.9)], 238.0)[0], 238.0)
		self.assertAlmostEqual(MODULE.line_of([made_run("Empty-first", 239.9), made_run("Empty-last", 236.0)], 238.0)[0], 235.0)
		self.assertIn("not checked", MODULE.line_of([made_run("Empty-first", 100.0, void="a game")], 238.0)[1])

	def test_report_lists_the_slowest_first(self) -> None:
		runs = [
			made_run("Empty-first", 239.9), made_run("Island", 200.0, gpu_ms=5.0), made_run("Terrain", 90.0, cpu_ms=9.0),
			made_run("Water", 239.5), made_run("Magic", 50.0, void="a game"), made_run("StressPhysics", 20.0),
			{"demo": "Cloth", "camera": "own camera", "failed": "exit code 1"},
		]
		said = MODULE.report(json.loads(json.dumps(runs)), {"card": "a card"}, argparse.Namespace(line=238.0, max_fps=240))
		self.assertIn("## Below the line: 2\n\n1. Terrain 90.0: processor", said)
		self.assertIn("2. Island 200.0: graphics card", said)
		self.assertIn("- Magic: a game", said)
		self.assertIn("- Cloth: exit code 1", said)
		self.assertIn("## Demos made to be too much", said)


class Lists(unittest.TestCase):
	def test_every_demo_of_the_lists_is_there_once(self) -> None:
		names = MODULE.MAIN_DEMOS + MODULE.HEAVY_DEMOS + [MODULE.EMPTY]
		self.assertEqual(len(names), len(set(names)))
		scripts = ROOT / "mono.engine/examples/assets/scripts"
		self.assertEqual([name for name in names if not (scripts / f"{name}.luau").is_file()], [])
		self.assertLessEqual(MODULE.FLIGHTS | set(MODULE.PIPELINES), set(names))


# Stands in for the client: writes what one leaves behind, notes that it ran, and hangs or fails where asked.
FAKE_CLIENT = """#!/usr/bin/env python3
import os, pathlib, sys, time
at = lambda flag: sys.argv[sys.argv.index(flag) + 1]
name = pathlib.Path(at("--script")).stem
assert at("--max-fps") == "240" and at("--width") == "2560" and "--headless" in sys.argv
open(os.environ["FAKE_LOG"], "a").write(name + "\\n")
if name == "Water":
	time.sleep(60)
if name == "Terrain":
	sys.exit(3)
gap = 8.0 if name == "Island" else 4.17
rows = "".join(f"{at},{gap},{gap - 1},{gap - 2}\\n" for at in range(1, 200))
pathlib.Path(at("--frame-timings")).write_text("frame,interval_ms,cpu_ms,gpu_ms\\n" + rows)
pathlib.Path(at("--frame-timings") + ".passes.csv").write_text("frame,pass,gpu_ms\\n190,shadow,5\\n")
pathlib.Path(at("--profile-snapshot")).write_text(pathlib.Path(os.environ["FAKE_SNAPSHOT"]).read_text())
"""


class Running(unittest.TestCase):
	def test_a_stopped_report_keeps_its_results_and_goes_on(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			root = Path(folder)
			scripts = root / "build/assets/examples/scripts"
			scripts.mkdir(parents=True)
			for name in ("Empty", "Island", "Terrain", "Water"):
				(scripts / f"{name}.luau").write_text("", encoding="utf-8")
			client = root / "build/client/client"
			client.parent.mkdir()
			client.write_text(FAKE_CLIENT, encoding="utf-8")
			client.chmod(0o755)
			(root / "snapshot").write_text(SNAPSHOT, encoding="utf-8")
			log = root / "log"
			environment = {**os.environ, "FAKE_LOG": str(log), "FAKE_SNAPSHOT": str(root / "snapshot")}
			command = [
				sys.executable, "-u", str(ROOT / "scripts/demos/demo-frame-rates.py"), "--build", str(root / "build"),
				"--out", str(root / "out"), "--warmup", "0.2", "--seconds", "0.5", "--core-limit", "1000",
				"--card-limit", "1000", "--desktop-limit", "1000",
			]

			# Stopped while the third demo hangs.
			run = subprocess.Popen([*command, "--only", "Island|Terrain|Water"], env=environment, stdout=subprocess.PIPE, text=True)
			until = time.monotonic() + 30
			while time.monotonic() < until and (not log.is_file() or "Water" not in log.read_text(encoding="utf-8")):
				time.sleep(0.05)
			run.send_signal(signal.SIGTERM)
			said = run.communicate(timeout=30)[0]
			self.assertEqual(run.returncode, 0, said)
			self.assertEqual(log.read_text(encoding="utf-8").split(), ["Empty", "Island", "Terrain", "Water"])
			self.assertIn("1. Island 125.0: graphics card: shadow", said)
			self.assertIn("- Terrain: exit code 3", said)
			self.assertIn("stopped by hand", said)

			# Started again without the one that hangs: Island is known, a failure is tried again.
			log.unlink()
			(scripts / "Water.luau").unlink()
			again = subprocess.run([*command, "--only", "Island|Terrain"], env=environment, capture_output=True, text=True, timeout=60)
			self.assertEqual(again.returncode, 0, again.stderr)
			self.assertEqual(log.read_text(encoding="utf-8").split(), ["Empty", "Terrain", "Empty"])
			self.assertIn("1. Island 125.0", again.stdout)


if __name__ == "__main__":
	unittest.main()
