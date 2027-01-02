#!/usr/bin/env python3
"""The Python producer for virtual devices, against a small host made here."""

from __future__ import annotations

import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEVICES = ROOT / "scripts" / "devices"
sys.path.insert(0, str(DEVICES))

from atomic_devices import MAX_LINE_BYTES, DeviceFeed, DeviceFeedError, default_token_path, encode  # noqa: E402


class Host:
	"""Takes one connection, answers its hello and keeps what came after it."""

	def __init__(self, answer: list[dict], after: list[dict] | None = None):
		self.answer = answer
		# Sent once the first sample is in.
		self.after = after or []
		self.lines: list[dict] = []
		self.folder = tempfile.TemporaryDirectory()
		self.token_file = Path(self.folder.name) / "devices.token"
		self.token_file.write_text("a token\n", encoding="utf-8")
		self.listener = socket.create_server(("127.0.0.1", 0))
		self.listener.settimeout(20)
		self.port = self.listener.getsockname()[1]
		self.sent_after = threading.Event()
		self.thread = threading.Thread(target=self._serve, daemon=True)
		self.thread.start()

	def _serve(self) -> None:
		connection, _ = self.listener.accept()
		with connection, connection.makefile("rwb") as stream:
			for line in stream:
				self.lines.append(json.loads(line))
				kind = self.lines[-1]["type"]
				replies = self.answer if kind == "hello" else self.after if kind == "sample" else []
				if kind == "sample":
					self.after = []
				for reply in replies:
					stream.write(encode(reply))
				stream.flush()
				if kind == "sample":
					self.sent_after.set()
				if any(reply["type"] == "error" for reply in replies):
					return

	def finish(self) -> list[dict]:
		self.thread.join(20)
		self.listener.close()
		self.folder.cleanup()
		if self.thread.is_alive():
			raise AssertionError("the producer did not close its connection")
		return self.lines


WELCOME = {"type": "welcome", "session": "bridge.1"}


class DeviceFeedTest(unittest.TestCase):
	def test_samples_ends_and_refusals(self) -> None:
		refusal = {"type": "refused", "source": "hand.left", "reason": "NotFound"}
		host = Host([WELCOME], [refusal])
		with DeviceFeed("test", host.port, host.token_file) as feed:
			self.assertEqual(feed.session, "bridge.1")
			feed.send("hand.left", {"tracked": True}, 0.5)
			self.assertTrue(host.sent_after.wait(20))
			feed.send("hand.right", {"tracked": False}, 0.6)
			feed.send("hand.left", {"tracked": True}, 0.7)
			refusals = feed.poll()
			while not refusals:
				refusals = feed.poll()
			self.assertEqual(refusals, [refusal])
			self.assertEqual(feed.poll(), [])
			feed.end("hand.left")
		lines = host.finish()
		self.assertEqual(lines[0], {"type": "hello", "version": 1, "token": "a token", "name": "test"})
		# Each source counts for itself.
		self.assertEqual(
			[(line["source"], line["sequence"], line["time"]) for line in lines[1:4]],
			[("hand.left", 1, 0.5), ("hand.right", 1, 0.6), ("hand.left", 2, 0.7)],
		)
		self.assertEqual(lines[4], {"type": "end", "source": "hand.left"})

	def test_a_refused_hello_and_a_missing_host_are_errors(self) -> None:
		host = Host([{"type": "error", "reason": "the token is wrong"}])
		with self.assertRaisesRegex(DeviceFeedError, "the token is wrong"):
			DeviceFeed("test", host.port, host.token_file)
		host.finish()
		with tempfile.TemporaryDirectory() as folder:
			with self.assertRaisesRegex(DeviceFeedError, "no token in"):
				DeviceFeed("test", 1, Path(folder) / "none")

	def test_what_the_host_cannot_read_is_refused_here(self) -> None:
		with self.assertRaises(ValueError):
			encode({"data": float("nan")})
		with self.assertRaises(ValueError):
			encode({"data": "x" * MAX_LINE_BYTES})

	@unittest.skipIf(sys.platform in ("win32", "darwin"), "the runtime folder of Linux")
	def test_the_token_is_looked_for_in_the_runtime_folder(self) -> None:
		before = os.environ.get("XDG_RUNTIME_DIR")
		try:
			os.environ["XDG_RUNTIME_DIR"] = "/run/user/1"
			self.assertEqual(default_token_path(8740), Path("/run/user/1/atomic-devices-8740.token"))
			del os.environ["XDG_RUNTIME_DIR"]
			with self.assertRaises(DeviceFeedError):
				default_token_path(8740)
		finally:
			os.environ.pop("XDG_RUNTIME_DIR", None)
			if before is not None:
				os.environ["XDG_RUNTIME_DIR"] = before

	def test_the_tracker_sends_what_it_records_and_the_fixture_is_its_own(self) -> None:
		fixture = (DEVICES / "fixtures" / "two_hands.jsonl").read_bytes()
		tracker = [sys.executable, str(DEVICES / "hand_tracker.py")]
		with tempfile.TemporaryDirectory() as folder:
			recorded = Path(folder) / "recorded.jsonl"
			subprocess.run([*tracker, "--synthetic", "4", "--offline", "--record", str(recorded)], check=True)
			self.assertEqual(recorded.read_bytes(), fixture)

			# A third of a second of it, through a socket.
			short = Path(folder) / "short.jsonl"
			short.write_bytes(b"".join(fixture.splitlines(keepends=True)[:20]))
			host = Host([WELCOME])
			subprocess.run(
				[*tracker, "--replay", str(short), "--port", str(host.port), "--token-file", str(host.token_file)],
				check=True,
				timeout=60,
			)
			lines = host.finish()
		samples = [line for line in lines if line["type"] == "sample"]
		expected = [json.loads(line) for line in fixture.splitlines()[:20]]
		self.assertEqual([sample["data"] for sample in samples], [entry["data"] for entry in expected])
		self.assertEqual([sample["time"] for sample in samples], [entry["time"] for entry in expected])
		self.assertEqual([line["source"] for line in lines if line["type"] == "end"], ["hand.left", "hand.right"])


if __name__ == "__main__":
	unittest.main()
