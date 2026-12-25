#!/usr/bin/env python3
"""Profile every staged top-level demo headlessly with periodic frame-graph snapshots.

Each demo runs for `--seconds`, writing one snapshot per `--interval` (each
covering only its own interval) plus the client log, under
`<build>/demo-profile/<demo>/`. Afterwards it prints, per demo, the spans with
the largest mean per-frame cost over every frame after the warm-up snapshots,
then the spans that rank high in the most demos.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
STRESS_DEMO = "PbrTextureUniqueStress.luau"
# Rows of FrameGraph::WriteSnapshot's per-span table: name, frames, mean, p50, p99, max.
SPAN_ROW = re.compile(r"^(?P<name>.+?)\s+(?P<frames>\d+)\s+(?P<mean>[0-9.]+)\s+[0-9.]+\s+[0-9.]+\s+[0-9.]+$")
FRAME_ROW = re.compile(r"^frame ms mean (?P<mean>[0-9.]+)")
WINDOW_ROW = re.compile(r"^window\s+(?P<frames>\d+) frames")


# Spans that only wrap other spans. Their cost is their children's, so they are
# left out of the rankings to let the work itself rank.
CONTAINER_SPANS = {
	"simulation", "Universe::Tick", "worlds (driver)", "World::Tick", "ecs.systems",
}


def staged_demos(build: Path) -> list[tuple[str, Path]]:
	items: list[tuple[str, Path]] = []
	items.extend(("script", path) for path in sorted((build / "assets/examples/scripts").glob("*.luau")))
	items.extend(("world", path) for path in sorted((build / "assets/examples/worlds").glob("*.a*")))
	return items


def client_command(client: Path, kind: str, demo: Path, width: int, height: int, max_fps: int, seconds: float) -> list[str]:
	"""The headless run of one demo for so many seconds, at a capped rate. `demo-frame-rates.py` uses it too."""
	command = [
		str(client),
		"--headless",
		"--entities", "0",
		"--frames", "1000000000",
		"--uncapped",
		"--max-fps", str(max_fps),
		"--width", str(width),
		"--height", str(height),
		"--profile-seconds", str(seconds),
	]
	if demo.name == STRESS_DEMO:
		command.extend(("--texture-budget-mib", "9216"))
	if demo.name.startswith("DataFactory"):
		command.append("--data-factory")
	command.extend(("--script" if kind == "script" else "--game", str(demo)))
	return command


def command_for(client: Path, kind: str, demo: Path, snapshot: Path, args: argparse.Namespace) -> list[str]:
	command = client_command(client, kind, demo, args.width, args.height, args.max_fps, args.seconds)
	return [*command, "--profile-snapshot", str(snapshot), "--profile-snapshot-interval", str(args.interval)]


# Returns the snapshot's frame count, mean frame time and each span's cost per
# frame of the window (its mean reading times the share of frames it appeared
# in). Spans are inclusive, so a parent's cost contains its children's.
def read_snapshot(path: Path) -> tuple[int, float, dict[str, float]]:
	frame = 0.0
	window = 1
	spans: dict[str, float] = {}
	in_table = False
	for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
		if match := FRAME_ROW.match(line):
			frame = float(match["mean"])
		elif match := WINDOW_ROW.match(line):
			window = max(1, int(match["frames"]))
		elif line.startswith("span "):
			in_table = True
		elif in_table and not line.strip():
			break
		elif in_table and (match := SPAN_ROW.match(line)):
			spans[match["name"].strip()] = float(match["mean"]) * int(match["frames"]) / window
	return window, frame, spans


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build", default=".cache/build/release")
	parser.add_argument("--seconds", type=float, default=10.0)
	parser.add_argument("--interval", type=float, default=1.0)
	parser.add_argument("--width", type=int, default=1280)
	parser.add_argument("--height", type=int, default=720)
	parser.add_argument("--max-fps", type=int, default=120)
	parser.add_argument("--top", type=int, default=5)
	parser.add_argument(
		"--warmup", type=int, default=1,
		help="leading snapshots left out of the ranking (startup frames: shader and target creation)",
	)
	parser.add_argument("--only", help="regular expression selecting demo filenames")
	parser.add_argument("--report-only", action="store_true", help="summarise existing output without running")
	args = parser.parse_args()

	build = (ROOT / args.build).resolve()
	client = build / "client/client"
	out_dir = build / "demo-profile"
	demos = staged_demos(build)
	if args.only:
		demos = [item for item in demos if re.search(args.only, item[1].name)]

	if not args.report_only:
		if not client.is_file():
			print(f"FAIL: client not found at {client}", file=sys.stderr)
			return 2
		environment = {**os.environ, "SDL_GPU_DRIVER": "vulkan", "SDL_AUDIODRIVER": "dummy"}
		for index, (kind, demo) in enumerate(demos, 1):
			item_dir = out_dir / demo.stem
			item_dir.mkdir(parents=True, exist_ok=True)
			for old in item_dir.glob("frame*.txt"):
				old.unlink()
			print(f"[{index}/{len(demos)}] {demo.name}", flush=True)
			with (item_dir / "client.log").open("w", encoding="utf-8") as log:
				try:
					result = subprocess.run(
						command_for(client, kind, demo, item_dir / "frame.txt", args),
						cwd=ROOT, env=environment, stdout=log, stderr=subprocess.STDOUT,
						timeout=args.seconds + 120,
					)
					if result.returncode != 0:
						print(f"  exited {result.returncode}", flush=True)
				except subprocess.TimeoutExpired:
					print("  timed out", flush=True)

	shared_rank: dict[str, list[tuple[str, float]]] = defaultdict(list)
	for _, demo in demos:
		item_dir = out_dir / demo.stem
		snapshots = sorted(item_dir.glob("frame-*.txt"), key=lambda path: int(path.stem.split("-")[-1]))
		snapshots = snapshots[args.warmup:]
		if not snapshots:
			print(f"\n{demo.stem}: no snapshots after warm-up")
			continue
		# Weighted by frames, so a second holding one long startup frame counts
		# as one frame rather than a tenth of the run.
		totals: dict[str, float] = defaultdict(float)
		frame_total = 0.0
		frame_count = 0
		for snapshot in snapshots:
			count, frame, spans = read_snapshot(snapshot)
			frame_total += frame * count
			frame_count += count
			for name, mean in spans.items():
				totals[name] += mean * count
		frame_count = max(1, frame_count)
		for name in totals:
			totals[name] /= frame_count
		ranked = sorted(
			((name, mean) for name, mean in totals.items() if name not in CONTAINER_SPANS),
			key=lambda item: item[1], reverse=True,
		)
		frame_mean = frame_total / frame_count
		print(f"\n{demo.stem}: frame mean {frame_mean:.3f} ms over {frame_count} frames in {len(snapshots)} snapshot(s)")
		for name, mean in ranked[: args.top]:
			print(f"  {mean:9.3f} ms  {name}")
		for name, mean in ranked[: args.top * 2]:
			shared_rank[name].append((demo.stem, mean))

	print("\nshared: spans in the most demos' top lists")
	shared = sorted(shared_rank.items(), key=lambda item: (len(item[1]), sum(m for _, m in item[1])), reverse=True)
	for name, hits in shared[: args.top * 3]:
		total = sum(m for _, m in hits)
		print(f"  {len(hits):3d} demos  {total:9.3f} ms summed  {name}")
	return 0


if __name__ == "__main__":
	sys.exit(main())
