"""What the machine did beside a run: who else used it, and what the card's own counters say."""

from __future__ import annotations

import hashlib
import os
from pathlib import Path
import platform
import re
import statistics
import subprocess
import threading
import time

# Programs that belong to the desktop. Their share is counted, but a browser that
# scrolls is let through up to the higher limit.
DESKTOP = ("Xorg", "Xwayland", "kwin", "plasma", "gnome-shell", "xdg-")
# Percent of the card another program may use over the whole run, the same for the desktop, and
# processor cores. A mean and not a peak: a chat window that blinks once spoils nothing.
CARD_LIMIT = 5
DESKTOP_LIMIT = 25
CORE_LIMIT = 3.0
# Percent of the time the main thread of a program may stand ready while no core takes it. A frame that
# this hits shows a long span in which the engine did nothing.
STARVED_LIMIT = 2.0
# The end of a run, which says whether what disturbed it is still there.
LAST_SECONDS = 10

# Columns of `nvidia-smi dmon` and what they are called in a result. Both bus columns
# count every program on the card and not only the one that is measured.
CARD_COLUMNS = {
	"pclk": "clock_mhz", "mclk": "memory_mhz", "gtemp": "celsius", "sm": "card_load", "pwr": "watts",
	"rxpci": "bus_to_card_mb_s", "txpci": "bus_from_card_mb_s",
}


def process_ticks(pid: int) -> int:
	"""Processor time of a process and its threads, in clock ticks. Zero when it is gone."""
	try:
		fields = Path(f"/proc/{pid}/stat").read_text(encoding="utf-8").rsplit(")", 1)[1].split()
		return int(fields[11]) + int(fields[12])
	except (OSError, IndexError, ValueError):
		return 0


def starved_ns(pid: int) -> int:
	"""How long the main thread of a process stood ready without a core, in nanoseconds. Zero when it is gone."""
	try:
		return int(Path(f"/proc/{pid}/schedstat").read_text(encoding="utf-8").split()[1])
	except (OSError, IndexError, ValueError):
		return 0


def busy_ticks() -> int:
	"""Processor time of the whole machine that was not idle, in clock ticks. Zero without /proc."""
	try:
		cells = [int(one) for one in Path("/proc/stat").read_text(encoding="utf-8").splitlines()[0].split()[1:]]
		return sum(cells[:3]) + sum(cells[5:8])
	except (OSError, IndexError, ValueError):
		return 0


def describe() -> dict[str, str]:
	"""This machine, with a `key` that changes when its results stop being comparable."""
	try:
		answer = subprocess.run(
			["nvidia-smi", "--query-gpu=name,driver_version", "--format=csv,noheader"],
			capture_output=True, text=True, timeout=10,
		).stdout.strip().splitlines()
		card, driver = (cell.strip() for cell in answer[0].split(","))
	except (OSError, subprocess.TimeoutExpired, IndexError, ValueError):
		card, driver = "not measured", "not measured"
	try:
		found = re.search(r"^model name\s*: (.+)$", Path("/proc/cpuinfo").read_text(encoding="utf-8"), re.M)
	except OSError:
		found = None
	cpu = f"{found[1] if found else platform.processor() or platform.machine()}, {os.cpu_count()} threads"
	key = hashlib.sha256("\n".join((cpu, card, driver, platform.system())).encode()).hexdigest()[:8]
	return {"key": key, "cpu": cpu, "card": card, "driver": driver, "system": platform.platform()}


def read_card(line: str, columns: list[str]) -> dict[str, float]:
	"""One line of `nvidia-smi dmon` by our names. A column that is a dash is left out."""
	cells = line.split()
	return {
		CARD_COLUMNS[name]: float(cell)
		for name, cell in zip(columns, cells) if name in CARD_COLUMNS and re.fullmatch(r"[0-9.]+", cell)
	}


def read_user(line: str) -> tuple[int, str, int] | None:
	"""Process, name and share of the card from one line of `nvidia-smi pmon -s u`."""
	cells = line.split()
	if line.startswith("#") or len(cells) < 5 or not cells[1].isdigit() or not cells[3].isdigit():
		return None
	return int(cells[1]), " ".join(cells[9:]) or cells[-1], int(cells[3])


class Watch:
	"""Looks at the machine once a second while a run goes on. `own` are the processes that belong to it."""

	def __init__(self) -> None:
		self.own: set[int] = set()
		# When, the cores this run used, the cores others used, and the percent of the time the main
		# thread that fared worst had none.
		self.cores: list[tuple[float, float, float, float]] = []
		self.card: list[tuple[float, dict[str, float]]] = []
		self.users: list[tuple[float, int, str, int]] = []
		self.users_seen = False
		self.stop = threading.Event()
		self.monitors: list[subprocess.Popen] = []
		self.threads: list[threading.Thread] = []

	def __enter__(self) -> "Watch":
		self.start(self.watch_cores)
		# One process each for the whole run. Asking anew every second costs a core more than the answer is worth.
		self.monitor(["nvidia-smi", "dmon", "-s", "pucmt", "-d", "1"], self.watch_card)
		self.monitor(["nvidia-smi", "pmon", "-s", "u", "-d", "1"], self.watch_users)
		return self

	def __exit__(self, *_: object) -> None:
		self.stop.set()
		for monitor in self.monitors:
			monitor.terminate()
		for thread in self.threads:
			thread.join(timeout=10)
		for monitor in self.monitors:
			monitor.wait(timeout=10)
			monitor.stdout.close()

	def start(self, work, *arguments: object) -> None:
		thread = threading.Thread(target=work, args=arguments, daemon=True)
		thread.start()
		self.threads.append(thread)

	def monitor(self, command: list[str], reader) -> None:
		try:
			process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
		except OSError:
			return
		self.monitors.append(process)
		self.start(reader, process.stdout)

	def watch_cores(self) -> None:
		tick = os.sysconf("SC_CLK_TCK")
		look = lambda: (
			time.monotonic(), busy_ticks(), {pid: (process_ticks(pid), starved_ns(pid)) for pid in list(self.own)}
		)
		before = look()
		while not self.stop.wait(1.0):
			now = look()
			seconds = now[0] - before[0]
			# A program that ended reads zero, which is no time that ran backwards.
			grown = [
				[max(0, new - old) for new, old in zip(numbers, before[2].get(pid, numbers))] for pid, numbers in now[2].items()
			]
			own = sum(ticks for ticks, _ in grown) / (seconds * tick)
			starved = max((ns for _, ns in grown), default=0) / (seconds * 1e7)
			self.cores.append((now[0], own, max(0.0, (now[1] - before[1]) / (seconds * tick) - own), starved))
			before = now

	def watch_card(self, lines) -> None:
		columns: list[str] = []
		for line in lines:
			if line.startswith("# gpu"):
				columns = line.lstrip("# ").split()
			elif not line.startswith("#") and columns:
				self.card.append((time.monotonic(), read_card(line, columns)))

	def watch_users(self, lines) -> None:
		for line in lines:
			self.users_seen = True
			if (user := read_user(line)) is not None:
				self.users.append((time.monotonic(), *user))

	def measured(self, start: float, end: float) -> dict[str, object]:
		"""What was seen between two moments of `time.monotonic`."""
		found = self.between(start, end)
		# Whether the reason is still there, in which case measuring again would end the same way.
		found["void_at_end"] = void_reason(self.between(max(start, end - LAST_SECONDS), end))
		return found

	def between(self, start: float, end: float) -> dict[str, object]:
		cores = [one for one in self.cores if start <= one[0] <= end]
		card = [reading for at, reading in self.card if start <= at <= end]
		used: dict[str, float] = {}
		for at, pid, name, load in self.users:
			if start <= at <= end and pid not in self.own:
				# There is a reading a second, and none for a program that is idle.
				used[name] = used.get(name, 0.0) + load / max(1.0, end - start)
		users = {name: round(load, 1) for name, load in used.items() if load >= 0.1}
		found: dict[str, object] = {"users": users, "users_seen": self.users_seen}
		if cores:
			found["own_cores"] = statistics.fmean(one[1] for one in cores)
			found["other_cores"] = statistics.fmean(one[2] for one in cores)
			found["starved_percent"] = statistics.fmean(one[3] for one in cores)
		for name in CARD_COLUMNS.values():
			if numbers := [reading[name] for reading in card if name in reading]:
				found[name] = statistics.median(numbers)
				if name.startswith("bus"):
					found[f"{name}_max"] = max(numbers)
		return found


def void_reason(machine: dict[str, object]) -> str:
	"""Why the times of a run do not count, or nothing."""
	for name, load in sorted(machine["users"].items(), key=lambda one: -one[1]):
		if load >= (DESKTOP_LIMIT if any(word in name for word in DESKTOP) else CARD_LIMIT):
			return f"{name} used {load:.0f} % of the card"
	if machine.get("starved_percent", 0.0) > STARVED_LIMIT:
		return f"the main thread had no core for {machine['starved_percent']:.1f} % of the time"
	if machine.get("other_cores", 0.0) > CORE_LIMIT:
		return f"other programs used {machine['other_cores']:.1f} cores"
	return ""
