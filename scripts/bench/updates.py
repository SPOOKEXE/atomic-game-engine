#!/usr/bin/env python3
"""Runs a demo without a window and says what it updated, and what of that was for nothing.

    just updates demo.terrain               ten seconds, after ten that are left out for loading
    just updates demo.terrain 30            thirty seconds
    just updates link.rings                 a server and a client, one report each
    just updates demo.oasis --flag demo.attributes=View=NAME
                                            from one of the views the demo has a name for

The ids are those of `just bench`. The report is Markdown, on the standard output
and in a file under `.cache/bench/updates/`. It counts and does not time, so any
build will do: `--preset dev --no-build` takes the one at hand.

A demo moves its own camera and its own world, and no option of the client stops
either. A named view keeps the camera in place in the demos that have them (see
docs/DEMOS.md), and things in the world still move. A place that is called
"unchanged" did nothing new in spite of that.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

import bench
import builds
import catalogue
from catalogue import Broken, Entry
from machine import Watch
import runs

SECONDS = 10


def run(entry: Entry, build: Path, folder: Path, seconds: int) -> list[Path]:
	"""Runs the programs of an entry and gives the report of each. Raises `Failed`."""
	folder.mkdir(parents=True, exist_ok=True)
	for old in folder.iterdir():
		old.unlink()
	report = lambda name: ["--updates-report", str(folder / f"{name}.md"), "--updates-after", str(runs.WARMUP)]
	total = str(runs.WARMUP + seconds)
	limit = runs.WARMUP + seconds + runs.PATIENCE
	with runs.Programs(folder, entry, Watch()) as programs:
		if entry.kind != "demo":
			command = [*runs.staged_server(entry, build), *report("server")]
			if entry.kind == "link":
				command += ["--listen", "0", "--transport", "datagram"]
			else:
				command += ["--seconds", total, *entry.args]
			programs.start("server", command, build)
		if entry.kind != "server":
			command = [*runs.staged_client(entry, build), "--profile-seconds", total, *report("client"), *entry.args]
			if entry.kind == "link":
				command += ["--connect", f"127.0.0.1:{programs.port()}"]
			programs.start("client", command, build)
			programs.end("client", limit)
		if entry.kind == "link":
			# The server has no end of its own here, and writes its report when it is told to stop.
			programs.running["server"].terminate()
		if entry.kind != "demo":
			programs.end("server", limit)
	written = [folder / f"{name}.md" for name in ("client", "server") if (folder / f"{name}.log").is_file()]
	if missing := [path.stem for path in written if not path.is_file()]:
		raise runs.Failed(f"the {missing[0]} wrote no report. Its log is {folder / missing[0]}.log")
	return written


def whole_seconds(text: str) -> int:
	if not text.isdigit() or not 1 <= int(text) <= 600:
		raise argparse.ArgumentTypeError(f"'{text}' is not a number of seconds from 1 to 600")
	return int(text)


def flag(text: str) -> tuple[str, str]:
	name, equals, value = text.partition("=")
	if not name or not equals:
		raise argparse.ArgumentTypeError(f"'{text}' is not NAME=VALUE")
	return name, value


def main(arguments: list[str]) -> int:
	parser = argparse.ArgumentParser(
		prog="just updates", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
	)
	parser.add_argument("id", help="an id of `just bench`: demo.*, server.* or link.*")
	parser.add_argument("seconds", nargs="?", type=whole_seconds, default=SECONDS, help=f"how long to count (default {SECONDS})")
	parser.add_argument(
		"--flag", metavar="NAME=VALUE", action="append", default=[], type=flag, help="a setting for the programs, as their own --flag"
	)
	parser.add_argument("--preset", default=builds.PRESET, help="build and run another CMake preset (default bench)")
	parser.add_argument("--no-build", action="store_true", help="use the programs as they were built last")
	args = parser.parse_args(arguments)

	if args.preset != builds.PRESET:
		builds.use(args.preset)
	known, _ = catalogue.load()
	# One that `just bench` leaves out can still be looked at.
	chosen = catalogue.choose(known, {}, [args.id])
	if len(chosen) != 1:
		raise Broken(f"'{args.id}' is {len(chosen)} entries, and this runs one")
	entry = chosen[0]
	if entry.kind == "suite":
		raise Broken(f"{entry.id} is a function benchmark. Only a program that runs a world has updates to count")
	entry.flags |= dict(args.flag)
	needed = {"demo": ["client"], "server": ["server"], "link": ["client", "server"]}[entry.kind]
	# Nothing is timed here, but a benchmark in another window would be disturbed.
	with bench.alone():
		if not args.no_build:
			print(f"building the {' and the '.join(needed)}", file=sys.stderr, flush=True)
			builds.make(needed)
		if absent := [name for name in needed if not (builds.TREE / name / name).is_file()]:
			raise Broken(f"there is no {absent[0]} in {builds.TREE}. Leave out --no-build, or name another --preset")
		print(f"running {entry.id} for {runs.WARMUP} + {args.seconds} s", file=sys.stderr, flush=True)
		try:
			reports = run(entry, builds.TREE, bench.STORE / "updates" / entry.id, args.seconds)
		except runs.Failed as error:
			raise Broken(f"{entry.id}: {error}") from error
	print("\n".join(path.read_text(encoding="utf-8") for path in reports))
	print("kept in " + ", ".join(str(path) for path in reports), file=sys.stderr)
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
