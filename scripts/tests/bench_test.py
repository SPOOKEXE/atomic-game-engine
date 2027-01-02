#!/usr/bin/env python3
"""Checks of `just bench` with made-up programs. No engine build and no graphics card."""

from __future__ import annotations

import contextlib
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/bench"))

import bench  # noqa: E402
import bottlenecks  # noqa: E402
import builds  # noqa: E402
import catalogue  # noqa: E402
import machine  # noqa: E402
import page  # noqa: E402
import results  # noqa: E402
import runs  # noqa: E402
import updates  # noqa: E402

SNAPSHOT = """atomic frame graph snapshot
window   400 frames over 5.000 s (bounds: 5.0 s, 20000 frames)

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


def made_report(program: str, frames: int, **totals: float) -> dict:
	"""A report as `core::BenchmarkReport` writes it."""
	return {
		"schema": 2, "program": program, "warmup_seconds": 10, "duration_seconds": 2.0, "frames": frames, "turns": frames * 8,
		"first_frame": 10, "dropped": {"spans": 0, "heap_scopes": 3},
		"totals": {"cpu_allocated_bytes": 4096.0 * frames, "upload_bytes": 2048.0 * frames, **totals},
		"levels": {"cpu_live_bytes": 5e6, "cpu_profiler_bytes": 1e6},
		"milliseconds": {
			"ecs": {"mean": 0.5, "p50": 0.4, "p95": 1.0, "p99": 2.0, "max": 3.0},
			"idle": {"mean": 2.0, "p50": 2.0, "p95": 2.0, "p99": 2.0, "max": 2.0},
			"frame": {"mean": 4.0, "p50": 4.0, "p95": 5.0, "p99": 6.0, "max": 7.0}, "gpu_wait": {"mean": 0.25},
		},
		"traffic": [{"label": "terrain", "active_frames": 3, "upload_bytes": 2048 * frames, "download_bytes": 0, "wait_ms": 1, "waits": 1}],
		"heap_live": [{"path": "ecs", "live_bytes": 4096, "allocated_bytes": 1, "allocations": 1}], "heap_churn": [],
		"heap_growth": [{"path": "ecs", "bytes_per_second": 2e5, "fit": 0.99}, {"path": "noise", "bytes_per_second": 9e9, "fit": 0.1}],
		"counters": {}, "update_frames": 50,
		"updates": [
			{"name": "render.slots", "verdict": "unchanged", "hits": 100, "visited": 5000, "changed": 0, "active_frames": 50, "changed_frames": 0},
			{"name": "game.system.idle", "verdict": "always", "hits": 50, "active_frames": 50, "changed_frames": 0},
			{"name": "render.busy", "verdict": "none", "hits": 50, "visited": 9000, "changed": 9000, "active_frames": 50, "changed_frames": 50},
		],
	}


def made_run(name: str = "demo.empty", **changes: object) -> dict:
	return {
		"schema": 1, "id": name, "program": "p1", "build": "p1", "revision": "abc", "dirty": False, "scene": "s", "settings": "x",
		"content": "c", "machine": {"key": "m"}, "signature": "", "at": "2026-12-27T10:00:00+00:00", "void": "", "failed": "",
		"notes": {"passes": [["shadow", 3.0]], "spans": [["draw slots", 0.5]], "spikes": [["script tasks", 4.7]]},
		"machine_state": {"users": {}}, "values": {}, **changes,
	}


class Tree(unittest.TestCase):
	"""A test with a folder that looks like the repository, and nothing of the real one written to."""

	def setUp(self) -> None:
		holder = tempfile.TemporaryDirectory()
		self.addCleanup(holder.cleanup)
		self.root = Path(holder.name)
		self.assets = self.root / catalogue.EXAMPLES
		self.entries = self.root / "entries.toml"
		self.entries.write_text("", encoding="utf-8")

	def demo(self, name: str, text: str = "") -> None:
		"""Writes `Cloth/Cloth.luau` for "Cloth.luau", or a path with a folder as it is."""
		path = self.assets / (name if "/" in name else f"{Path(name).stem}/{name}")
		path.parent.mkdir(parents=True, exist_ok=True)
		path.write_text(text, encoding="utf-8")

	def load(self, text: str = ""):
		self.entries.write_text(text, encoding="utf-8")
		return catalogue.load(self.root, self.entries)


class Catalogue(Tree):
	def test_what_is_there_needs_no_line(self) -> None:
		self.demo("My Demo.luau")
		self.demo("ArenaPad.luau")
		self.demo("Room.luau", "-- Run it:\n--     client --script Room.luau --render-pipeline Room.pipeline\n")
		self.demo("Room.pipeline")
		self.demo("Room/Room.client.luau")
		self.demo("Storm.aworld")
		suite = self.root / "mono.engine/ecs/benchmarks/Store.cpp"
		suite.parent.mkdir(parents=True)
		suite.write_text('TEST_SUITE_ID("engine.ecs.bench.store")\n', encoding="utf-8")
		known, _ = self.load()
		self.assertEqual(set(known), {"demo.my-demo", "demo.room", "demo.storm", "suite.engine.ecs.bench.store"})
		self.assertEqual(known["demo.room"].pipeline, "Room/Room.pipeline")
		self.assertEqual(known["suite.engine.ecs.bench.store"].scene, "bench_ecs:engine.ecs.bench.store")

	def test_a_variant_takes_from_its_base(self) -> None:
		self.demo("Cloth.luau")
		known, skipped = self.load("""
			[[entry]]
			id = "demo.cloth"
			tags = ["core"]
			args = ["--one"]
			was = ["demo.sheet"]
			[[entry]]
			id = "demo.cloth.old-solver"
			base = "demo.cloth"
			flags = { "deform.solver" = "old" }
			[[entry]]
			id = "link.cloth"
			scene = "Cloth/Cloth.luau"
		""")
		other = known["demo.cloth.old-solver"]
		self.assertEqual((other.scene, other.args, other.tags), ("Cloth/Cloth.luau", ["--one"], []))
		self.assertEqual(other.settings(), "--one --flag deform.solver=old")
		chosen = lambda *words: [entry.id for entry in catalogue.choose(known, skipped, list(words))]
		self.assertEqual(chosen("@core"), ["demo.cloth"])
		self.assertEqual(chosen("demo.sheet"), ["demo.cloth"])
		self.assertEqual(chosen("*.cloth*", "demo.cloth"), ["demo.cloth", "demo.cloth.old-solver", "link.cloth"])
		with self.assertRaisesRegex(catalogue.Broken, "nothing is called 'cloth'. Near it: demo.cloth"):
			chosen("cloth")

	def test_a_broken_file_says_all_that_is_wrong(self) -> None:
		self.demo("Cloth.luau")
		self.demo("cloth.luau")
		with self.assertRaisesRegex(catalogue.Broken, "both Cloth/Cloth.luau and cloth/cloth.luau have this id"):
			self.load()
		(self.assets / "cloth/cloth.luau").unlink()
		for text, said in (
			('[[entry]]\nid = "Demo.X"', "is no id"),
			('[[entry]]\nid = "demo.cloth"\nminutes = 5', "unknown key 'minutes'"),
			('[[entry]]\nid = "demo.cloth"\nseconds = 5', "'seconds' is from 10 to 60"),
			('[[entry]]\nid = "demo.cloth"\ntags = "core"', "'tags' must be a list"),
			('[[entry]]\nid = "demo.a"\nbase = "demo.b"\n[[entry]]\nid = "demo.b"\nbase = "demo.a"', "leads back to itself"),
			('[[entry]]\nid = "demo.a"\nbase = "demo.none"', "no 'demo.none' to be its base"),
			('[[entry]]\nid = "server.a"', "there is no scene ''"),
			('[[entry]]\nid = "server.a"\nbase = "demo.cloth"\nkind = "demo"', "does not go with its id"),
			('[[entry]]\nid = "demo.cloth"\nwas = ["demo.cloth"]', "in `was` is in use"),
			('[[skip]]\nid = "demo.gone"\nwhy = "x"', "skipped and not there"),
			('[[skip]]\nid = "demo.cloth"', "needs an id and why"),
			("[[entries]]\n", "unknown table"),
			("nonsense", "entries.toml"),
		):
			with self.subTest(said), self.assertRaisesRegex(catalogue.Broken, said):
				self.load(text)

	def test_the_scene_is_all_it_is_made_of(self) -> None:
		self.demo("Cloth.luau", 'local Kit = require(libraries.Kit.Parts)\n')
		self.demo("Cloth/libraries/Kit/Parts.luau", "return 1")
		entry = self.load()[0]["demo.cloth"]
		seen = {catalogue.scene_hash(entry, self.assets)}
		self.demo("Cloth/libraries/Kit/Parts.luau", "return 2")
		seen.add(catalogue.scene_hash(entry, self.assets))
		self.demo("Cloth/Cloth.client.luau")
		seen.add(catalogue.scene_hash(entry, self.assets))
		self.demo("Other.luau")
		seen.add(catalogue.scene_hash(entry, self.assets))
		self.assertEqual(len(seen), 3)

	def test_the_real_entries_can_be_read(self) -> None:
		known, skipped = catalogue.load()
		core = catalogue.choose(known, skipped, ["@core"])
		# The set has to end within 25 minutes.
		self.assertLessEqual(sum(runs.WARMUP + runs.measured(entry) + 5 for entry in core), 25 * 60)
		self.assertEqual({entry.kind for entry in core}, {"demo", "server", "link"})


class Reading(unittest.TestCase):
	def test_figures_are_for_each_frame_and_second(self) -> None:
		values = runs.report_values(made_report("client", 100, net_received_bytes=5000.0))
		self.assertEqual(values["cpu_allocated_bytes_per_frame"], 4096)
		self.assertEqual(values["net_received_bytes_per_second"], 2500)
		self.assertNotIn("net_received_bytes_per_frame", values)
		# A slope that does not fit its points is no growth.
		self.assertEqual(values["heap_growth_per_second"], 2e5)
		self.assertEqual((values["part_ecs_ms"], values["gpu_wait_ms_mean"]), (0.5, 0.25))
		self.assertNotIn("part_idle_ms", values)
		server = runs.report_values(made_report("server", 60, tick_overruns=6.0))
		self.assertEqual((server["ticks_per_second"], server["tick_ms_p99"], server["tick_overruns_per_tick"]), (30, 6.0, 0.1))

	def test_only_measured_frames_count(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "timings.csv"
			rows = ["0,,90,"] + [f"{at},100,90,50" for at in range(1, 10)]
			rows += [f"{at},{25 if at == 60 else 4},2,{'' if at % 2 else 3},{20 if at == 60 else 0}" for at in range(10, 110)] + ["110,99,99,99,0"]
			path.write_text("frame,interval_ms,cpu_ms,gpu_ms,core_wait_ms\n" + "\n".join(rows) + "\n", encoding="utf-8")
			Path(f"{path}.passes.csv").write_text("frame,pass,gpu_ms\n5,shadow,40\n12,shadow,100\n14,sky,50\n", encoding="utf-8")
			values, passes, found = runs.read_timings(path, 10, 100)
			self.assertEqual(found, 100)
			self.assertAlmostEqual(values["fps"], 1000 * 100 / (99 * 4 + 25))
			self.assertEqual((values["longest_ms"], values["loading_longest_ms"], values["late_percent"]), (25, 100, 1))
			# The late frame waited 20 of its 25 ms for a core.
			self.assertEqual(values["longest_own_ms"], 5)
			self.assertEqual((values["cpu_ms_p99"], values["gpu_ms_mean"]), (2, 3))
			self.assertEqual(passes, [("shadow", 2.0), ("sky", 1.0)])
			with self.assertRaisesRegex(runs.Failed, "no frame was drawn"):
				runs.read_timings(path, 500, 10)

	def test_spans_are_for_each_drawn_frame(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "frame.txt"
			path.write_text(SNAPSHOT, encoding="utf-8")
			spans, spikes = runs.read_spans(path)
		# 200 readings of 0.6 ms over 100 drawn frames. Wrappers and the card's own rows are left out.
		self.assertEqual([name for name, _ in spans], ["binding.luau.__index", "draw slots", "script tasks"])
		self.assertAlmostEqual(spans[0][1], 1.2)
		self.assertEqual(spikes[0], ("script tasks", 4.704))

	def test_a_suite_gives_its_rows(self) -> None:
		text = "# mono bench report v1\nbench\te.s\t70\t30\t7\t1\tcall\tone row\nbench\te.other\t9\t1\t7\t1\tcall\tno\n"
		self.assertEqual(runs.read_suite(text, "e.s"), {"ns_one row": 70})
		with self.assertRaises(runs.Failed):
			runs.read_suite(text, "e.none")

	def test_a_disturbance_passes_or_stays(self) -> None:
		watch = machine.Watch()
		for seconds, still in ((range(0, 30), False), (range(0, 60), True)):
			watch.users = [(float(at), 7, "a_game", 20) for at in seconds]
			found = watch.measured(0.0, 59.0)
			self.assertEqual((bool(found["void_at_end"]), machine.void_reason(found)[:11]), (still, "a_game used"))

	@unittest.skipUnless(sys.platform == "linux", "reads /proc")
	def test_a_program_without_a_core_is_seen(self) -> None:
		core = min(os.sched_getaffinity(0))
		spin = f"import os, time\nos.sched_setaffinity(0, {{{core}}})\nend = time.monotonic() + 3.5\nwhile time.monotonic() < end: pass"
		watch = machine.Watch()
		pair = [subprocess.Popen([sys.executable, "-c", spin]) for _ in range(2)]
		watch.own = {pair[0].pid}
		started = time.monotonic()
		watch.start(watch.watch_cores)
		for one in pair:
			one.wait()
		watch.stop.set()
		found = watch.measured(started, time.monotonic())
		# Two on one core: each stands ready for about half of the time, and longer when others want the core too.
		self.assertGreater(found["starved_percent"], 20)
		self.assertIn("had no core", machine.void_reason({**found, "users": {}}))

	def test_a_suite_leans_by_a_tenth(self) -> None:
		before, after = made_run(values={"ns_a": 100, "ns_b": 100, "ns_gone": 5}), made_run(values={"ns_a": 105, "ns_b": 150})
		self.assertEqual(results.leaning(before, after).split(), "b: 100 ns to 150 ns, +50 %".split())

	def test_a_change_reaches_suites_and_their_variants(self) -> None:
		known = {name: catalogue.Entry(name, "suite", scene) for name, scene in (
			("suite.a", "bench_a:a"), ("suite.a.big", "bench_a:a"), ("suite.b", "bench_b:b"), ("suite.gone", "bench_c:gone"),
			("suite.left-out", "bench_a:a"),
		)}
		known["demo.one"] = catalogue.Entry("demo.one", "demo", "One/One.luau")
		with tempfile.TemporaryDirectory() as folder:
			history = results.History(Path(folder) / "history.jsonl")
			history.add({**made_run("suite.a"), "signature": "old"})
			history.add({**made_run("suite.b"), "signature": "same"})
			found = bench.affected_by({"a": "new", "b": "same"}, known, {"suite.left-out": "why"}, history)
		self.assertEqual([entry.id for entry in found], ["suite.a", "suite.a.big"])

	def test_two_presets_are_compared_on_request(self) -> None:
		a, b = made_run(), {**made_run(), "preset": "bench-o1"}
		self.assertEqual((results.comparable(a, b), results.comparable(a, b, any_preset=True)), ("the presets differ", ""))

	def test_the_card_and_its_users(self) -> None:
		columns = "gpu pwr gtemp mtemp sm mem enc dec jpg ofa mclk pclk fb bar1 ccpm rxpci txpci".split()
		read = machine.read_card("    0     63     40      -     17      1      3      0      0      0  10251   2550   3879   3961      0    388      -", columns)
		self.assertEqual(read, {"watts": 63, "celsius": 40, "card_load": 17, "memory_mhz": 10251, "clock_mhz": 2550, "bus_to_card_mb_s": 388})
		self.assertEqual(machine.read_user("    0       1178   C+G     14      0      -      -      -      -    kwin_wayland   "), (1178, "kwin_wayland", 14))
		self.assertIsNone(machine.read_user("    0        736     G      -      -      -      -      -      -    Xorg"))
		reason = machine.void_reason
		self.assertEqual(reason({"users": {"firefox": 9, "kwin_wayland": 20}}), "firefox used 9 % of the card")
		self.assertEqual(reason({"users": {"kwin_wayland": 20}, "other_cores": 1.0}), "")
		self.assertIn("4.5 cores", reason({"users": {}, "other_cores": 4.5}))


class Judging(unittest.TestCase):
	def verdicts(self, name: str, left: list[float], right: list[float], spread: float = 0.0) -> str:
		sides = [[made_run(values={name: value}) for value in side] for side in (left, right)]
		found = results.compare(*sides, lambda _: spread)
		return found[0].verdict if found else "left out"

	def test_a_count_needs_one_pair_and_its_spread(self) -> None:
		name = "upload_bytes_per_frame"
		self.assertEqual(self.verdicts(name, [100000], [103000]), "changed")
		self.assertEqual(self.verdicts(name, [100000], [100500]), "same")
		self.assertEqual(self.verdicts(name, [100000], [103000], spread=0.05), "same")
		self.assertEqual(self.verdicts(name, [0], [103000]), "changed")
		self.assertEqual(self.verdicts("heap_growth_per_second", [0], [2000]), "left out")
		self.assertEqual(self.verdicts("cpu_profiler_bytes", [1], [2]), "left out")

	def test_a_time_needs_three_pairs_that_do_not_overlap(self) -> None:
		name = "cpu_ms_p50"
		self.assertEqual(self.verdicts(name, [1.0], [2.0]), "no answer")
		self.assertEqual(self.verdicts(name, [1.0, 1.1, 1.05], [2.0, 2.1, 2.2]), "changed")
		# Each pair agrees, and still the two lie in one another.
		self.assertEqual(self.verdicts(name, [1.0, 1.5, 2.0], [1.4, 1.9, 2.4]), "same")
		self.assertEqual(self.verdicts(name, [1.0, 1.0, 1.0], [1.01, 1.01, 1.01]), "same")
		# A disturbed run keeps its counts and loses its times.
		a = [made_run(values={name: 1.0, "draw_calls_per_frame": 10.0}, void="a game")] * 3
		b = [made_run(values={name: 2.0, "draw_calls_per_frame": 20.0})] * 3
		self.assertEqual([one.verdict for one in results.compare(a, b, lambda _: 0.0)], ["no answer", "changed"])

	def test_a_cause_is_only_named_below_the_line(self) -> None:
		base = {"fps": 180.0, "cpu_ms_mean": 1.0, "cpu_ms_p99": 2.0, "gpu_ms_mean": 1.0, "gpu_ms_p99": 2.0}
		for change, cause in (
			({"gpu_ms_mean": 9.0}, "graphics card: shadow 3.00 ms"), ({"cpu_ms_mean": 9.0}, "processor: draw slots 0.50 ms"),
			({"cpu_ms_p99": 9.0}, "processor in some frames: script tasks 4.70 ms"),
			({"gpu_ms_p99": 9.0}, "graphics card in some frames"), ({}, "waits"),
		):
			with self.subTest(cause):
				self.assertTrue(results.judge(made_run(values=base | change), 238).startswith(cause))
		self.assertEqual(results.judge(made_run(values=base | {"fps": 239.0}), 238), "")

	def test_the_history_survives_a_cut_line_and_knows_its_spread(self) -> None:
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "deep/history.jsonl"
			history = results.History(path)
			for value in (100.0, 104.0):
				history.add(made_run(values={"draw_calls_per_frame": value}))
			with path.open("a", encoding="utf-8") as file:
				file.write('{"schema": 1, "id": "demo.em')
			history = results.History(path)
			history.add(made_run(values={"draw_calls_per_frame": 500.0}, program="p2"))
			history.add(made_run(values={"draw_calls_per_frame": 900.0}, scene="other"))
			history.add(made_run(values={"cpu_ms_p50": 9.0}, void="a game"))
			history.add(made_run(values={"cpu_ms_p50": 1.0}))
			history.add(made_run(failed="exit code 1"))
			history = results.History(path)
			self.assertEqual(len(history.rows), 7)
			self.assertEqual(len(history.good("demo.new", ["demo.empty"])), 6)
			self.assertAlmostEqual(history.spread(made_run(), "draw_calls_per_frame"), 4 / 102)
			self.assertEqual(history.spread(made_run(), "cpu_ms_p50"), 0)

	def test_the_page_stands_alone(self) -> None:
		rows = [
			made_run(values={"cpu_ms_p50": 1.0, "fps": 200.0}), made_run(values={"cpu_ms_p50": 2.0}, scene="new"),
			made_run(void="x", values={"cpu_ms_p50": 9.0}), made_run("suite.a", values={"ns_</script> row": 5.0}),
		]
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "page.html"
			self.assertIn("4 runs of 2 entries", page.write(path, rows, {}))
			text = path.read_text(encoding="utf-8")
			self.assertEqual(text.count("<circle"), 4)
			self.assertEqual((text.count("<line "), text.count("</script>")), (4, 1))
			self.assertNotIn("http", text)
			self.assertIn("No run is stored yet", (page.write(path, [], {}), path.read_text(encoding="utf-8"))[1])


# Stands in for the client and the server: writes what one leaves behind, and hangs, stops the
# session or fails where a scene asks for it. `cost` beside it is what a build differs in.
FAKE = """#!/usr/bin/env python3
import json, os, pathlib, signal, sys, time
at = lambda flag: sys.argv[sys.argv.index(flag) + 1]
here = pathlib.Path(sys.argv[0])
server = here.name == "server"
name = pathlib.Path(at("--game" if server or "--game" in sys.argv else "--script")).stem
with open(os.environ["FAKE_LOG"], "a") as log:
	log.write(here.name + " " + name + "\\n")
if "--updates-report" in sys.argv:
	assert "--benchmark-report" not in sys.argv and at("--updates-after") == "0"
	if name == "Terrain":
		sys.exit(0)
	if "--listen" in sys.argv:
		# It ends well when it is told to stop, as the real one does.
		signal.signal(signal.SIGTERM, lambda *_: None)
		print("replication listening on 127.0.0.1:4242 over datagram", flush=True)
		signal.pause()
	else:
		assert at("--seconds" if server else "--profile-seconds") == "3"
	flags = [sys.argv[index + 1] for index, word in enumerate(sys.argv) if word == "--flag"]
	pathlib.Path(at("--updates-report")).write_text(f"# Updates of the {here.name} {name} {flags}\\n")
	sys.exit(0)
cost = float((here.parent / "cost").read_text())
report = json.loads(os.environ["FAKE_" + here.name.upper()])
report["totals"]["draw_calls"] = report["frames"] * 100 * cost
if name == "Water" and pathlib.Path(os.environ["FAKE_STOP"]).exists():
	os.kill(os.getppid(), signal.SIGTERM)
	time.sleep(60)
if name == "Terrain":
	print("[error] the ground is gone")
	sys.exit(3)
if server and "--listen" in sys.argv:
	print("replication listening on 127.0.0.1:4242 over datagram", flush=True)
	while not pathlib.Path(at("--benchmark-report")).with_name("left").exists():
		time.sleep(0.01)
	# A server writes its report after the client has gone.
	time.sleep(0.5)
if not server:
	assert at("--max-fps") == "240" and at("--width") == "2560" and "--headless" in sys.argv
	frames = pathlib.Path(at("--frame-timings"))
	frames.write_text("frame,interval_ms,cpu_ms,gpu_ms\\n" + "".join(f"{n},8,{2 * cost},7\\n" for n in range(1, 111)))
	pathlib.Path(f"{frames}.passes.csv").write_text("frame,pass,gpu_ms\\n50,shadow,500\\n")
	pathlib.Path(at("--profile-snapshot")).write_text("")
	if "--connect" in sys.argv:
		assert at("--connect") == "127.0.0.1:4242"
		(frames.parent / "left").touch()
pathlib.Path(at("--benchmark-report")).write_text(json.dumps(report))
"""


class Whole(Tree):
	"""The command from its words to its answer."""

	def setUp(self) -> None:
		super().setUp()
		self.tree = self.root / "tree"
		examples = self.tree / "assets/examples"
		examples.parent.mkdir(parents=True)
		for name in ("Empty", "Island", "Terrain", "Water"):
			self.demo(f"{name}.luau")
		examples.symlink_to(self.assets)
		self.program(1.0)
		self.log, self.stop = self.root / "log", self.root / "stop"
		self.entries.write_text('[[entry]]\nid = "link.island"\nscene = "Island/Island.luau"\n', encoding="utf-8")
		load = catalogue.load
		store = self.root / "store"
		for target, name, value in (
			(builds, "TREE", self.tree), (builds, "make", lambda targets: None),
			(builds, "copy_scenes", lambda folder: (folder / "assets").exists() or (folder / "assets").symlink_to(self.tree / "assets")),
			(builds, "is_dirty", lambda: True), (catalogue, "load", lambda: load(self.root, self.entries)),
			(bench, "STORE", store), (bench, "HISTORY", store / "history.jsonl"), (bench, "BUILDS", store / "builds"),
			(machine, "CARD_LIMIT", 1000), (machine, "DESKTOP_LIMIT", 1000), (machine, "CORE_LIMIT", 1000.0),
			(machine.Watch, "monitor", lambda *_: None), (runs, "WARMUP", 0), (runs, "MEASURED", 0),
		):
			patch = mock.patch.object(target, name, value)
			patch.start()
			self.addCleanup(patch.stop)
		environment = mock.patch.dict(os.environ, {
			"FAKE_LOG": str(self.log), "FAKE_STOP": str(self.stop),
			"FAKE_CLIENT": json.dumps(made_report("client", 100)), "FAKE_SERVER": json.dumps(made_report("server", 60)),
		})
		environment.start()
		self.addCleanup(environment.stop)
		before = signal.getsignal(signal.SIGTERM)
		runs.stop_on_signal()
		self.addCleanup(signal.signal, signal.SIGTERM, before)

	def program(self, cost: float) -> None:
		"""The next build of both programs. Only what it costs is another."""
		for name in ("client", "server"):
			folder = self.tree / name
			folder.mkdir(parents=True, exist_ok=True)
			(folder / name).write_text(f"{FAKE}# {cost}\n", encoding="utf-8")
			(folder / name).chmod(0o755)
			(folder / "cost").write_text(str(cost), encoding="utf-8")

	def bench(self, *words: str) -> tuple[int, str]:
		"""What it returned and printed."""
		said = io.StringIO()
		with contextlib.redirect_stdout(said):
			code = bench.main(list(words))
		return code, said.getvalue()

	def ran(self) -> list[str]:
		found = self.log.read_text(encoding="utf-8").splitlines() if self.log.is_file() else []
		self.log.unlink(missing_ok=True)
		return found

	def test_a_stopped_set_goes_on(self) -> None:
		self.assertIn("5 programs' entries", self.bench()[1])
		self.assertEqual(self.ran(), [])
		self.stop.touch()
		with self.assertRaises(KeyboardInterrupt):
			self.bench("demo.*")
		self.assertEqual(self.ran(), ["client Empty", "client Island", "client Terrain", "client Water"])
		self.stop.unlink()
		code, said = self.bench("demo.*")
		self.assertEqual((code, self.ran()), (0, ["client Terrain", "client Water"]))
		self.assertIn("demo.island: 125.0 fps, CPU 2.00 ms, GPU 7.00 ms (from before)", said)
		self.assertIn("below 238 fps. graphics card: shadow 5.00 ms", said)
		self.assertIn("demo.terrain: the client ended with exit code 3: [error] the ground is gone", said)
		self.assertEqual(self.bench("demo.*", "--strict")[0], 1)
		self.ran()
		self.bench("demo.island", "--again")
		self.assertEqual(self.ran(), ["client Island"])
		# A variable makes it another thing to measure, so the runs above do not stand for it.
		self.bench("demo.*", "--env", "SOME=1")
		self.assertEqual(len(self.ran()), 4)

	def test_builds_are_kept_and_compared_in_turns(self) -> None:
		self.bench("--keep", "first")
		self.assertEqual(self.ran(), [])
		self.program(1.2)
		code, said = self.bench("demo.island", "--against", "first", "--strict")
		self.assertEqual((code, len(self.ran())), (1, 6))
		self.assertRegex(said, r"3 pair\(s\), \d+ of \d+ figures changed")
		self.assertRegex(said, r"draw_calls_per_frame +100\.0 +-> +120\.0 +\+20\.0 %")
		self.assertRegex(said, r"cpu_ms_p50 +2\.00 ms +-> +2\.40 ms")
		order = [row["pair"]["side"] for row in results.History(bench.HISTORY).rows]
		self.assertEqual("".join(order), "ABBAAB")
		# What is there already is not measured again, and a build against itself finds nothing.
		self.bench("demo.island", "--against", "first")
		self.assertEqual(self.ran(), [])
		code, said = self.bench("demo.island", "--against", "self", "--pairs", "1", "--strict")
		self.assertEqual((code, len(self.ran())), (0, 2))
		self.assertIn("1 pair(s), 0 of", said)
		# A set names what a new build changed since the last one.
		self.program(1.5)
		self.assertRegex(self.bench("demo.island")[1], r"counts that changed since \w+ of(.|\n)*draw_calls_per_frame +120\.0 +-> +150\.0")
		with self.assertRaisesRegex(catalogue.Broken, "no build is kept for 'nothing'. Kept are:\n  first"):
			self.bench("demo.island", "--against", "nothing")
		with self.assertRaisesRegex(catalogue.Broken, "another build is kept as 'first'"):
			self.bench("--keep", "first")
		for cost in (2.0, 3.0, 4.0, 5.0):
			self.program(cost)
			self.bench("demo.empty")
		self.assertEqual(sorted(one.named for one in builds.load(bench.BUILDS)), [False, False, False, True])

	def test_a_link_measures_both_ends(self) -> None:
		_, said = self.bench("link.island")
		self.assertEqual(self.ran(), ["server Island", "client Island"])
		self.assertRegex(said, r"server_tick_ms_p50 +4\.00 ms")
		self.assertRegex(said, r"cpu_ms_p50 +2\.00 ms")
		self.assertIn("3 heap_scopes lost", said)

	def test_what_was_updated_for_nothing_is_listed(self) -> None:
		_, said = self.bench("demo.empty")
		self.assertRegex(said, r"updated for nothing, a frame, (.*)`just updates demo\.empty`")
		self.assertRegex(said, r"render\.slots +unchanged +2\.0 calls +100 rows +0\.0 new")
		self.assertRegex(said, r"game\.system\.idle +always +1\.0 calls\n")
		self.assertNotIn("render.busy", said)
		# A build from before they were counted, and a run it left in the history.
		old = {name: value for name, value in made_report("client", 100).items() if not name.startswith("update")}
		with mock.patch.dict(os.environ, {"FAKE_CLIENT": json.dumps(old)}):
			self.assertNotIn("updated for nothing", self.bench("demo.empty", "--again")[1])
		row = results.History(bench.HISTORY).rows[0]
		del row["notes"]["updates"], row["notes"]["update_frames"]
		self.assertNotIn("updated for nothing", results.details(row))

	def test_updates_are_counted_on_request(self) -> None:
		def ask(*words: str) -> str:
			said = io.StringIO()
			with contextlib.redirect_stdout(said), contextlib.redirect_stderr(io.StringIO()):
				self.assertEqual(updates.main(list(words)), 0)
			return said.getvalue()

		self.assertEqual(
			ask("demo.island", "3", "--flag", "demo.attributes=View=Shore"),
			"# Updates of the client Island ['demo.attributes=View=Shore']\n\n",
		)
		self.assertEqual(self.ran(), ["client Island"])
		self.assertEqual(ask("link.island", "3"), "# Updates of the client Island []\n\n# Updates of the server Island []\n\n")
		self.assertEqual(self.ran(), ["server Island", "client Island"])
		for words, wrong in (
			(["demo.*"], "is 4 entries"), (["demo.terrain", "3"], "the client wrote no report"), (["demo.nothing"], "nothing is called"),
		):
			with self.subTest(wrong), self.assertRaisesRegex(catalogue.Broken, wrong):
				ask(*words)
		# None of it is a measurement, so nothing goes into the history.
		self.assertEqual(results.History(bench.HISTORY).rows, [])

	def test_two_sessions_do_not_measure_each_other(self) -> None:
		with bench.alone(), self.assertRaisesRegex(catalogue.Broken, "another `just bench`"):
			self.bench("demo.empty")

	def test_odd_words_are_refused(self) -> None:
		for words, said in (
			(["demo.empty", "--pairs", "0"], "not a number from 1 to 9"), (["demo.empty", "--pairs", "many"], "1 to 9"),
			(["demo.empty", "--seconds", "5"], "unrecognized"),
		):
			errors = io.StringIO()
			with self.subTest(said), contextlib.redirect_stderr(errors), self.assertRaises(SystemExit):
				self.bench(*words)
			self.assertIn(said, errors.getvalue())


class Bottlenecks(unittest.TestCase):
	"""Reading the dumps of `just bottlenecks`. Its runs are those of `just bench`."""

	def setUp(self) -> None:
		holder = tempfile.TemporaryDirectory()
		self.addCleanup(holder.cleanup)
		self.store = Path(holder.name)
		patch = mock.patch.object(bottlenecks, "STORE", self.store)
		patch.start()
		self.addCleanup(patch.stop)
		folder = self.store / "demo.room"
		folder.mkdir()
		# Seven seconds of ten frames. The second is cut short by loading, and is no window.
		for number, (covered, high) in enumerate([(1, 90), (0.2, 99), (1, 1), (1, 2), (1, 3), (1, 4), (1, 9)], 1):
			(folder / f"frame-{number}.txt").write_text(
				f"window   40 frames over {covered:.3f} s (bounds: 5.0 s, 20000 frames)\n\n"
				"span                                frames     mean      p50      p99      max\n"
				f"Renderer::Render views                  10    2.000    2.000    2.000   10.000\n"
				f"draw slots                              20    0.500    0.500    0.500   {high:.3f}\n"
				"gpu shadow                              10    9.000    9.000    9.000    9.000\n\nworst 1 frames\n",
				encoding="utf-8",
			)
		frames = "frame,interval_ms,cpu_ms,gpu_ms\n" + "".join(f"{n},100,1,7\n" for n in range(1, 71))
		(folder / "timings.csv").write_text(frames, encoding="utf-8")
		(folder / "folded.csv").write_text(frames, encoding="utf-8")
		(folder / "timings.csv.passes.csv").write_text(
			"frame,pass,gpu_ms\n1,shadow,80\n" + "".join(f"{n},shadow,{3 if n == 70 else 1}\n" for n in range(21, 71)), encoding="utf-8"
		)
		(folder / "stacks.folded").write_text("frame;draw slots 5000\nframe;mirror;draw slots 15000\n", encoding="utf-8")
		(folder / "first").write_text("61", encoding="utf-8")
		self.folder = folder

	def test_the_last_whole_seconds_are_read(self) -> None:
		bars = {(bar.side, bar.name): bar for bar in bottlenecks.cpu_bars("demo.room", self.folder)}
		slots = bars["cpu", "draw slots"]
		self.assertEqual((slots.windows, slots.typical, slots.worst), ([1, 2, 3, 4, 9], 3, 9))
		# Twice in a drawn frame at half a millisecond, and 20 ms of its own over ten frames.
		self.assertEqual((slots.mean, slots.own, slots.path), (1.0, 2.0, "frame;mirror;draw slots"))
		self.assertNotIn(("cpu", "gpu shadow"), bars)
		(shadow,) = bottlenecks.gpu_bars("demo.room", self.folder)
		self.assertEqual((shadow.typical, shadow.worst, shadow.median), (1, 3, 1))
		self.assertAlmostEqual(shadow.mean, 52 / 50)

	def test_the_report_names_a_spoiled_run(self) -> None:
		state = {"users": {}, "starved_percent": 9.0}
		(self.folder / "snapshots.machine.json").write_text(json.dumps(state), encoding="utf-8")
		text = bottlenecks.report(["demo.room"], 1)
		self.assertIn("- demo.room: the main thread had no core for 9.0 % of the time", text)
		self.assertIn("| `shadow` | 1.00 | 3.00 | 1.00 | 1.04 |", text)
		self.assertIn("1 smaller ones are in", text)
		self.assertEqual(len(json.loads((self.store / "bars.json").read_text(encoding="utf-8"))), 3)


class Commands(unittest.TestCase):
	def test_two_commands_run_in_turns(self) -> None:
		done = subprocess.run(
			[sys.executable, str(ROOT / "scripts/bench/bench.py"), "--a", "echo 5 ms", "--b", "echo 6 ms", "--pairs", "3",
			 "--no-counters", "--number", "said=([0-9]+) ms"], capture_output=True, text=True,
		)
		self.assertEqual(done.returncode, 0, done.stderr)
		self.assertRegex(done.stdout, r"said +5\.000 +6\.000 +\+20\.0%")


if __name__ == "__main__":
	unittest.main()
