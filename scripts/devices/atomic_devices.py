"""Feeds virtual devices of a running client or Studio. Standard library only.

    from atomic_devices import DeviceFeed

    with DeviceFeed("my tracker") as feed:
        feed.send("hand.left", {"tracked": True, "pinch": 0.4})

The host has to be started with `--device-bridge PORT`. A script in the game has to
make a device with `ExternalSource = "hand.left"`. See docs/engine/VIRTUAL_DEVICES.md.
"""

from __future__ import annotations

import json
import os
import select
import socket
import sys
import time
from pathlib import Path

VERSION = 1
DEFAULT_PORT = 8740
# What the host takes in one line.
MAX_LINE_BYTES = 64 * 1024


class DeviceFeedError(RuntimeError):
    """The host refused the connection, or it is gone."""


def default_token_path(port: int) -> Path:
    """Where the host puts its token when it was not told a file."""
    folder = {"win32": "LOCALAPPDATA", "darwin": "TMPDIR"}.get(sys.platform, "XDG_RUNTIME_DIR")
    root = os.environ.get(folder)
    if not root:
        raise DeviceFeedError(f"{folder} is not set, so name the host's token file")
    return Path(root) / f"atomic-devices-{port}.token"


def encode(message: dict) -> bytes:
    """One message as the host reads it. NaN and infinity are refused here."""
    line = json.dumps(message, separators=(",", ":"), allow_nan=False).encode()
    if len(line) > MAX_LINE_BYTES:
        raise ValueError(f"a message of {len(line)} bytes is longer than {MAX_LINE_BYTES}")
    return line + b"\n"


class DeviceFeed:
    """One connection. Every source has its own sequence, counted here."""

    def __init__(self, name: str, port: int = DEFAULT_PORT, token_file: Path | None = None, timeout: float = 5.0):
        path = token_file or default_token_path(port)
        try:
            token = path.read_text(encoding="utf-8").splitlines()[0]
        except (OSError, IndexError) as failure:
            raise DeviceFeedError(f"no token in {path}. Is the host running with --device-bridge {port}?") from failure
        try:
            self._socket = socket.create_connection(("127.0.0.1", port), timeout)
        except OSError as failure:
            raise DeviceFeedError(f"nothing listens on 127.0.0.1:{port}") from failure
        self._socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._incoming = b""
        self._sequences: dict[str, int] = {}
        self.refusals: list[dict] = []
        try:
            self._socket.sendall(encode({"type": "hello", "version": VERSION, "token": token, "name": name}))
            answer = self._wait(timeout)
        except BaseException:
            self._socket.close()
            raise
        self.session: str = answer["session"]

    def send(self, source: str, data: object, timestamp: float | None = None) -> None:
        """Sends one sample. The host answers only when it refuses, see `poll`."""
        sequence = self._sequences.get(source, 0) + 1
        self._sequences[source] = sequence
        message = {
            "type": "sample",
            "source": source,
            "sequence": sequence,
            "time": time.monotonic() if timestamp is None else timestamp,
            "data": data,
        }
        self._write(encode(message))

    def end(self, source: str) -> None:
        """Says that a source has stopped, so its device disconnects now."""
        self._write(encode({"type": "end", "source": source}))

    def poll(self) -> list[dict]:
        """The refusals that came since the last call, without waiting."""
        while select.select([self._socket], [], [], 0)[0]:
            self._receive()
        for message in self._messages():
            self._notice(message)
        refusals, self.refusals = self.refusals, []
        return refusals

    def close(self) -> None:
        self._socket.close()

    def __enter__(self) -> "DeviceFeed":
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def _write(self, line: bytes) -> None:
        try:
            self._socket.sendall(line)
        except OSError as failure:
            raise DeviceFeedError("the host closed the connection") from failure

    def _receive(self) -> None:
        try:
            chunk = self._socket.recv(65536)
        except OSError as failure:
            raise DeviceFeedError("the host closed the connection") from failure
        if not chunk:
            for message in self._messages():
                self._notice(message)
            raise DeviceFeedError("the host closed the connection")
        self._incoming += chunk

    def _messages(self) -> list[dict]:
        *lines, self._incoming = self._incoming.split(b"\n")
        return [json.loads(line) for line in lines if line]

    def _notice(self, message: dict) -> None:
        if message.get("type") == "error":
            raise DeviceFeedError(f"the host refused: {message.get('reason')}")
        if message.get("type") == "refused":
            self.refusals.append(message)

    def _wait(self, timeout: float) -> dict:
        until = time.monotonic() + timeout
        while True:
            for message in self._messages():
                if message.get("type") == "welcome":
                    return message
                self._notice(message)
            left = until - time.monotonic()
            if left <= 0 or not select.select([self._socket], [], [], left)[0]:
                raise DeviceFeedError("the host did not answer")
            self._receive()
