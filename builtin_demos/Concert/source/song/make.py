# Makes the song: `uv run python make.py OUT.mp3 [STEMS]`. Tracks are played side by side and kept in STEMS, so a change to
# one part makes only that part again: `python make.py OUT.mp3 STEMS drums choir` names what to make anew.
import json
import os
import subprocess
import sys
import time
from concurrent.futures import ProcessPoolExecutor, as_completed

import numpy as np

import band
import cast
import score
import voice

RATE = band.RATE


def _stereo(track, pan):
    return np.stack([track * np.sqrt((1 - pan) / 2), track * np.sqrt((1 + pan) / 2)]) * 1.41


def _sing(kind, singers, how, speed):
    out = np.zeros((2, band.COUNT))
    mouths = []
    for index, singer in enumerate(singers):
        track = np.zeros(band.COUNT)
        for number, (beat, line_how, text, line) in enumerate(score.words()):
            if line_how not in how:
                continue
            lift = score.LIFT if beat >= score.LIFT_BAR * 4 else 0
            part = singer.get("part", "tune")
            tune = [(b, l, {"tune": n, "low": n - 12, "high": n + 12, "third": voice.third(n, lift)}[part]) for b, l, n in line]
            seed = index * 1000 + number
            try:
                sound, second, mouth = voice.sing(
                    text, tune, singer["voice"], speed=speed, body=singer["body"], edge=singer.get("edge", 3),
                    detune=singer.get("detune", np.random.default_rng(seed).normal(0, 0.07)), seed=seed,
                    vibrato=singer.get("vibrato", 0.26 if kind == "choir" else 0.05),
                    late=singer.get("late", np.random.default_rng(seed + 1).normal(0.004, 0.012)))
            except ValueError as error:
                print("left out:", kind, singer["voice"], error, flush=True)
                continue
            loud = np.sqrt(np.mean(sound ** 2)) + 1e-9
            voice.place(track, sound, second, 0.13 / loud)
            if index == 0:
                mouths.append((beat, line_how, text, mouth))
        out += _stereo(track, singer.get("pan", 0)) * singer.get("gain", 0.6)
    return out, mouths


def lead():
    return _sing("lead", cast.LEAD, ("Lead", "All"), 0.85)


def choir():
    return _sing("choir", cast.CHOIR, ("All", "Crowd"), 0.85)


def gang():
    """Shouted answers, the crowd that sings alone, and its hey on two and four."""
    out, mouths = _sing("gang", cast.GANG, ("Gang", "Crowd"), 1.0)
    for name, first, bars in band.SHOUTS:
        for bar in range(bars):
            for beat in (1, 3):
                for index, singer in enumerate(cast.GANG):
                    at = (score.START[name] + first + bar) * 4 + beat
                    track = np.zeros(int(1.2 * RATE))
                    sound, second, _ = voice.sing("Hey!", [(1.0, 0.7, 57 + (index % 3) * 4)], singer["voice"], speed=1.0,
                                                  body=singer["body"], edge=5, vibrato=0, seed=at * 10 + index)
                    voice.place(track, sound, second, 0.16 / (np.sqrt(np.mean(sound ** 2)) + 1e-9))
                    both = _stereo(track, singer["pan"])
                    for ear in (0, 1):
                        band._put(out[ear], both[ear] * 0.4, (at - 1) * score.BEAT)
    return out, mouths


PARTS = {
    "rhythm": band.rhythm_guitars, "solo": band.lead_guitars, "bass": band.bass, "drums": band.drums,
    "orchestra": band.orchestra, "organ": band.organ, "siren": band.siren, "crowd": band.crowd,
    "lead": lead, "choir": choir, "gang": gang,
}


def _make(name, stems):
    begun = time.time()
    made = PARTS[name]()
    if isinstance(made, tuple):
        made, mouths = made
        json.dump(mouths, open(f"{stems}/{name}.json", "w"))
    np.save(f"{stems}/{name}.npy", made.astype(np.float32))
    return name, time.time() - begun


# Loudness of each part in the mix, dB under full scale where it plays, and how much of it goes into the room.
MIX = {"rhythm": (-19.5, .06), "solo": (-20.5, .22), "bass": (-20, 0), "drums": (-16, .14), "orchestra": (-24, .3), "organ": (-24, .5),
       "siren": (-31, .6), "crowd": (-32, .1), "lead": (-15.4, .18), "choir": (-20, .36), "gang": (-20.5, .35)}


def _level(track):
    """Loudness where it is not silent."""
    power = (track ** 2).mean(0)
    blocks = power[: len(power) // 4410 * 4410].reshape(-1, 4410).mean(1)
    played = blocks[blocks > blocks.max() * 1e-3]
    return np.sqrt(played.mean())


def mix(stems, out):
    tracks = {}
    for name, (loud, wet) in MIX.items():
        track = np.load(f"{stems}/{name}.npy").astype(np.float64)
        tracks[name] = track * 10 ** (loud / 20) / _level(track)
    voices = np.sqrt(np.convolve((tracks["lead"] ** 2).mean(0)[::64], np.ones(200) / 200, "same"))
    duck = 1 - 0.38 * np.clip(voices / 0.09, 0, 1)
    duck = np.interp(np.arange(band.COUNT), np.arange(len(duck)) * 64, duck)
    for name in ("rhythm", "orchestra", "solo"):
        tracks[name] = tracks[name] * duck
    # Air and bite for the singer, and no rumble.
    for ear in (0, 1):
        for name in ("lead", "choir", "gang"):
            tracks[name][ear] = band._bell(band._filter(tracks[name][ear], "highpass", 130), 4200, 3.5, 0.8)
        tracks["lead"][ear] = np.tanh(tracks["lead"][ear] * 4.5) / 3.6
    dry = sum(tracks.values())
    wet = band.room(sum(tracks[name] * share for name, (_, share) in MIX.items()), 2.3, 5200, 3)
    whole = dry + wet * 0.9
    # The desk: gentle glue, then a limiter that never lets a peak through.
    loud = np.sqrt(np.convolve((whole ** 2).mean(0)[::64], np.ones(120) / 120, "same"))
    glue = np.minimum(1, (0.2 / np.maximum(loud, 1e-6)) ** 0.35)
    whole *= np.interp(np.arange(band.COUNT), np.arange(len(glue)) * 64, glue)
    # The watch begins far off, and the lights take a breath before the end.
    beats = np.array([0, 24, 31.5, 32, 128, 129, 156, 160, 271, 273, 300, 304, 400])
    ride = np.array([.3, .5, .72, 1, 1, .8, .95, 1, 1, .5, .72, 1, 1])
    whole *= np.interp(np.arange(band.COUNT) / RATE / score.BEAT, beats, ride)
    whole = np.tanh(whole * 2.0) * 0.93
    fade = int(2.5 * RATE)
    whole[:, -fade:] *= np.linspace(1, 0, fade) ** 1.5
    raw = (np.clip(whole.T, -1, 1) * 32767).astype("<i2").tobytes()
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", "2", "-i", "-", "-map_metadata", "-1",
                    "-c:a", "libmp3lame", "-b:a", "192k", out], input=raw, check=True)
    return whole


if __name__ == "__main__":
    out = sys.argv[1]
    stems = sys.argv[2] if len(sys.argv) > 2 else "stems"
    os.makedirs(stems, exist_ok=True)
    wanted = [n for n in PARTS if n in sys.argv[3:] or not os.path.exists(f"{stems}/{n}.npy")]
    with ProcessPoolExecutor(min(6, max(1, len(wanted)))) as pool:
        for job in as_completed([pool.submit(_make, name, stems) for name in wanted]):
            print("made %s in %.0f s" % job.result(), flush=True)
    if os.environ.get("MIX", "1") == "1":
        mix(stems, out)
        print("mixed", out)
