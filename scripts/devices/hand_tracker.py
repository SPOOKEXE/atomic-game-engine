#!/usr/bin/env python3
"""Sends two tracked hands to the virtual devices "hand.left" and "hand.right".

    hand_tracker.py --synthetic 10            two hands that a formula moves
    hand_tracker.py --replay FILE             what a recording holds, at its own pace
    hand_tracker.py --camera 0 --model hand_landmarker.task

The camera needs `mediapipe` and `opencv-python`, for example with
`uv run --with mediapipe --with opencv-python scripts/devices/hand_tracker.py ...`,
and the model file that Google's Hand Landmarker guide links to. Nothing else does:

    https://developers.google.com/edge/mediapipe/solutions/vision/hand_landmarker

`--record FILE` keeps what is sent. The demo `VirtualHands.luau` shows it.

A sample is `tracked`, `confidence` from 0 to 1, `pinch` from 0 (open) to 1 (thumb and
index finger touch), and `landmarks`: 21 points in metres around the middle of the hand,
x to the right of the picture, y down it and z away from the camera. They say how the
hand is shaped and turned, not where it is in the room.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import time
from collections.abc import Iterator
from pathlib import Path

from atomic_devices import DEFAULT_PORT, DeviceFeed, DeviceFeedError, encode

SOURCES = {"Left": "hand.left", "Right": "hand.right"}
WRIST, THUMB_TIP, INDEX_KNUCKLE, INDEX_TIP = 0, 4, 5, 8

# How far to the side the tips of an open hand are, thumb first, in metres.
FINGERS_APART = (0.11, 0.025, 0.0, -0.02, -0.04)

# One sample: seconds since the start, the source, and its data.
Sample = tuple[float, str, dict]


def pinch_of(points: list[list[float]]) -> float:
    """How closed the thumb and the index finger are, against the size of the palm."""
    palm = math.dist(points[WRIST], points[INDEX_KNUCKLE])
    if palm <= 1e-6:
        return 0.0
    gap = math.dist(points[THUMB_TIP], points[INDEX_TIP]) / palm
    # Tips that touch are about a fifth of a palm apart, and an open hand is past one.
    return min(1.0, max(0.0, (1.0 - gap) / 0.8))


def hand_sample(points: list[list[float]], confidence: float) -> dict:
    rounded = [[round(axis, 5) for axis in point] for point in points]
    return {
        "tracked": True,
        "confidence": round(confidence, 4),
        "pinch": round(pinch_of(rounded), 4),
        "landmarks": rounded,
    }


def synthetic(seconds: float, rate: float = 30.0) -> Iterator[Sample]:
    """Two hands that open and close, the right one half a turn behind the left."""
    for frame in range(int(seconds * rate)):
        now = frame / rate
        for name, source in SOURCES.items():
            side = -1.0 if name == "Left" else 1.0
            phase = now * math.pi + (0.0 if name == "Left" else math.pi)
            closed = 0.5 - 0.5 * math.cos(phase)
            points = [[0.0, 0.08, 0.0]]
            for finger in range(5):
                spread = FINGERS_APART[finger] * side
                length = 0.05 if finger == 0 else 0.08
                for joint in range(1, 5):
                    reach = joint / 4
                    # The tips of thumb and index finger meet when the hand closes.
                    curl = closed * reach * (1.0 if finger < 2 else 0.6)
                    points.append([
                        spread * (1.0 - curl) + (-0.03 * -side) * curl * (finger < 2),
                        0.02 - length * reach * (1.0 - 0.6 * curl),
                        -0.03 * curl,
                    ])
            # The right hand leaves the picture for a moment, as real ones do.
            if name == "Right" and 1.0 <= now % 4.0 < 1.3:
                yield now, source, {"tracked": False}
            else:
                yield now, source, hand_sample(points, 0.95)


def replay(path: Path) -> Iterator[Sample]:
    with path.open(encoding="utf-8") as lines:
        for number, line in enumerate(lines, 1):
            if not line.strip():
                continue
            entry = json.loads(line)
            try:
                yield float(entry["time"]), entry["source"], entry["data"]
            except (KeyError, TypeError, ValueError) as failure:
                raise SystemExit(f"{path}:{number}: not a recorded sample") from failure


def camera(index: int, model: Path) -> Iterator[Sample]:
    """Hands in front of a camera. Imported here, so the rest runs without them."""
    try:
        import cv2
        import mediapipe as mp
    except ImportError as failure:
        raise SystemExit(f"the camera needs mediapipe and opencv-python: {failure}") from failure
    vision = mp.tasks.vision
    options = vision.HandLandmarkerOptions(
        base_options=mp.tasks.BaseOptions(model_asset_path=str(model)),
        running_mode=vision.RunningMode.VIDEO,
        num_hands=2,
    )
    capture = cv2.VideoCapture(index)
    if not capture.isOpened():
        raise SystemExit(f"camera {index} does not open")
    started = time.monotonic()
    last = -1
    seen: set[str] = set()
    try:
        with vision.HandLandmarker.create_from_options(options) as landmarker:
            while True:
                good, picture = capture.read()
                if not good:
                    raise SystemExit("the camera stopped")
                now = time.monotonic() - started
                # The landmarker wants every time to be after the one before.
                last = max(last + 1, int(now * 1000))
                frame = mp.Image(image_format=mp.ImageFormat.SRGB, data=cv2.cvtColor(picture, cv2.COLOR_BGR2RGB))
                result = landmarker.detect_for_video(frame, last)
                found: dict[str, dict] = {}
                for hand, points in zip(result.handedness, result.hand_world_landmarks):
                    source = SOURCES.get(hand[0].category_name)
                    if source is not None and source not in found:
                        found[source] = hand_sample([[p.x, p.y, p.z] for p in points], hand[0].score)
                for source, data in found.items():
                    yield now, source, data
                for source in seen - found.keys():
                    yield now, source, {"tracked": False}
                seen |= found.keys()
    finally:
        capture.release()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    what = parser.add_mutually_exclusive_group(required=True)
    what.add_argument("--synthetic", type=float, metavar="SECONDS")
    what.add_argument("--replay", type=Path, metavar="FILE")
    what.add_argument("--camera", type=int, metavar="INDEX")
    parser.add_argument("--model", type=Path, default=Path("hand_landmarker.task"))
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--token-file", type=Path)
    parser.add_argument("--record", type=Path, metavar="FILE", help="write every sample as a JSON line")
    parser.add_argument("--offline", action="store_true", help="only record, with no host and no waiting")
    arguments = parser.parse_args()
    if arguments.offline and arguments.record is None:
        parser.error("--offline needs --record")

    if arguments.synthetic is not None:
        samples = synthetic(arguments.synthetic)
    elif arguments.replay is not None:
        samples = replay(arguments.replay)
    else:
        samples = camera(arguments.camera, arguments.model)

    record = arguments.record.open("wb") if arguments.record else None
    try:
        feed = None if arguments.offline else DeviceFeed("hand_tracker.py", arguments.port, arguments.token_file)
        started = time.monotonic()
        for when, source, data in samples:
            if record is not None:
                record.write(encode({"time": round(when, 4), "source": source, "data": data}))
            if feed is None:
                continue
            time.sleep(max(0.0, when - (time.monotonic() - started)))
            feed.send(source, data, when)
            for refusal in feed.poll():
                print(f"{refusal['source']}: {refusal['reason']}", file=sys.stderr)
        if feed is not None:
            for source in SOURCES.values():
                feed.end(source)
            feed.close()
    except DeviceFeedError as failure:
        print(f"hand_tracker: {failure}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 0
    finally:
        if record is not None:
            record.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
