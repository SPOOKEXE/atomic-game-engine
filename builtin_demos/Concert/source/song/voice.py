# Singers. A line is spoken by Kokoro-82M (Apache 2.0), taken apart into pitch, colour and breath by the WORLD vocoder, and
# put together again on the tune: every vowel starts on its note and is held for as long as the note is, and what stands
# between two vowels goes before the beat, as singers do it.
import hashlib
import os

import numpy as np
import pyworld
from scipy.ndimage import gaussian_filter1d
from scipy.signal import resample_poly

import score

RATE = 24000
STEP = 0.005
CACHE = os.environ.get("CONCERT_CACHE", os.path.expanduser("~/.cache/concert-demo/song/cache"))
VOWELS = set("AIOQWYiuæɑɔəɛɜɪʊʌᵊᵻɚɝaeoɐ")
SILENT = set(" ,.!?;:—…\"“”()")
STRESS = set("ˈˌː")

_pipes = {}


def _speak(text, voice, speed):
    """The spoken line and where each sound of it begins and ends."""
    key = hashlib.sha1(f"{text}|{voice}|{speed}|2".encode()).hexdigest()[:16]
    path = f"{CACHE}/{key}.npz"
    if not os.path.exists(path):
        from kokoro import KPipeline
        kind = voice[0]
        if kind not in _pipes:
            _pipes[kind] = KPipeline(lang_code=kind, repo_id="hexgrad/Kokoro-82M", device="cpu")
        parts = list(_pipes[kind](text, voice=voice, speed=speed))
        assert len(parts) == 1, text
        spoken = parts[0]
        spans = spoken.pred_dur.numpy().astype(float)
        audio = spoken.audio.numpy().astype(np.float64)
        ends = np.cumsum(spans) * (len(audio) / RATE / spans.sum())
        os.makedirs(CACHE, exist_ok=True)
        f0, times = pyworld.harvest(audio, RATE, f0_floor=60, f0_ceil=420, frame_period=STEP * 1000)
        colour = pyworld.cheaptrick(audio, f0, times, RATE)
        breath = pyworld.d4c(audio, f0, times, RATE)
        apart = f"{path}.{os.getpid()}.npz"
        np.savez(apart, sounds=np.array(list(spoken.phonemes)), ends=ends, f0=f0, colour=colour, breath=breath)
        os.replace(apart, path)
    kept = np.load(path)
    return list(kept["sounds"]), kept["ends"], kept["f0"], kept["colour"], kept["breath"]


def _syllables(sounds, ends):
    """Spans in seconds: for each vowel its own, and the sounds before it. The last item is what follows the last vowel."""
    before, out, open_at = [], [], None
    last_vowel = None
    for index, sound in enumerate(sounds):
        # The first of the ends belongs to the mark that opens the line.
        begin, end = ends[index], ends[index + 1]
        if sound in STRESS:
            open_at = begin if open_at is None else open_at
            continue
        begin, open_at = (begin if open_at is None else open_at), None
        if sound in SILENT:
            continue
        if sound in VOWELS:
            opens = "".join(sounds[:index]).rstrip("ˈˌ").endswith(" ")
            out.append({"vowel": [begin, end], "before": before, "sound": str(sound), "opens": opens})
            before, last_vowel = [], index
        elif sound == "ɹ" and last_vowel == index - 1 and out[-1]["sound"] in "ɜəɑɔɛɪʊ":
            # An r sung on belongs to its vowel.
            out[-1]["vowel"][1] = end
        else:
            before.append([begin, end])
    return out, before


def sing(text, line, voice, *, speed=0.85, body=1.0, edge=0.0, detune=0.0, vibrato=0.3, seed=0, late=0.0):
    """The line sung: samples at 24 kHz, the beat-free second they start at, and (second, sound) for the mouth.

    `line` holds (beat, beats, midi). `body` under 1 makes the throat larger, `edge` lifts the ring of a trained voice."""
    sounds, ends, f0, colour, breath = _speak(text, voice, speed)
    parts, after = _syllables(sounds, ends)
    if len(parts) == len(line) + 1:
        # "Our" is spoken in two and sung in one.
        for index in range(len(parts) - 1):
            first, second = parts[index], parts[index + 1]
            if first["sound"] == "W" and first["opens"] and second["sound"] == "ə" and not second["before"]:
                first["vowel"][1] = second["vowel"][1]
                del parts[index + 1]
                break
    if len(parts) != len(line):
        raise ValueError(f"{text}: {len(line)} notes for {len(parts)} vowels in {''.join(sounds)}")
    random = np.random.default_rng(seed)

    # Pieces of time: from where to where in the song, and from where to where in the spoken line.
    lead = 0.35
    origin = line[0][0] * score.BEAT - lead
    at = lambda beat: beat * score.BEAT - origin
    pieces, mouth, spans = [], [], []
    for index, part in enumerate(parts):
        begins = at(line[index][0]) + (random.normal(0, 0.006) if index else 0)
        room = 0.3 if index == 0 else 0.42 * (at(line[index][0]) - at(line[index - 1][0]))
        length = sum(b - a for a, b in part["before"])
        squeeze = min(0.85, room / length) if length > 0 else 1
        cursor = begins - length * squeeze
        opened = cursor
        for a, b in part["before"]:
            pieces.append((cursor, cursor + (b - a) * squeeze, a, b))
            cursor += (b - a) * squeeze
        spans.append([opened, begins, None])
        mouth.append((opened, "-" if part["before"] else part["sound"]))
        mouth.append((begins, part["sound"]))
    length = sum(b - a for a, b in after)
    close = at(line[-1][0] + line[-1][1]) - length * 0.9
    for index, part in enumerate(parts):
        begins = spans[index][1]
        stops = spans[index + 1][0] if index + 1 < len(parts) else close
        a, b = part["vowel"]
        have, want = b - a, stops - begins
        if want <= have:
            pieces.append((begins, stops, a, b))
        else:
            # The middle is held; a vowel that glides, as in night, waits before its glide.
            head, foot = (0.28, 0.45) if part["sound"] in "AIOQWY" else (0.35, 0.65)
            first, last = have * head, have * (1 - foot)
            pieces.append((begins, begins + first, a, a + first))
            pieces.append((begins + first, stops - last, a + first, a + have * foot))
            pieces.append((stops - last, stops, a + have * foot, b))
        spans[index][2] = stops
    cursor = close
    for a, b in after:
        pieces.append((cursor, cursor + (b - a) * 0.9, a, b))
        cursor += (b - a) * 0.9
    mouth.append((close, "-"))
    pieces.sort()

    count = int((cursor + 0.12) / STEP)
    clock = np.arange(count) * STEP
    source = np.full(count, -1.0)
    for begin, end, a, b in pieces:
        inside = (clock >= begin) & (clock < end)
        source[inside] = a + (clock[inside] - begin) / max(end - begin, 1e-6) * (b - a)
    silent = source < 0
    place = np.clip(source / STEP, 0, len(f0) - 1.001)
    low = place.astype(int)
    share = (place - low)[:, None]
    logs = np.log(colour + 1e-16)
    shape = np.exp(logs[low] * (1 - share) + logs[low + 1] * share)
    air = breath[low] * (1 - share) + breath[low + 1] * share
    voiced = f0[np.round(place).astype(int)] > 0

    # The tune: glides, a scoop into long notes, a vibrato that wakes late.
    tune = np.zeros(count)
    wave = np.zeros(count)
    level = np.ones(count)
    for index, (beat, beats, note) in enumerate(line):
        begins, stops = spans[index][1], spans[index][2]
        turn = begins - 0.03
        until = spans[index + 1][1] - 0.03 if index + 1 < len(line) else clock[-1] + 1
        inside = (clock >= (turn if index else -1)) & (clock < until)
        since = clock[inside] - begins
        tune[inside] = note - 0.9 * np.exp(-np.maximum(since, 0) / 0.05) * (0.4 + 0.6 * (beats >= 1))
        depth = np.clip((since - 0.28) / 0.35, 0, 1) * vibrato * min(1, beats)
        wave[inside] = depth
        held = (clock >= begins) & (clock < stops)
        voiced |= held
        # Vowels of a spoken line fade; sung ones stand.
        loud = np.sqrt(shape[held].sum(1)) if held.any() else np.array([1.0])
        level[held] = np.clip(np.median(loud) / np.maximum(loud, 1e-9), 0.6, 2.2)
    tune = gaussian_filter1d(tune, 0.018 / STEP)
    drift = gaussian_filter1d(random.normal(0, 1, count), 0.12 / STEP)
    drift *= 0.09 / max(drift.std(), 1e-9)
    tune += drift + detune + wave * np.sin(2 * np.pi * (5.4 + random.normal(0, 0.2)) * clock + random.uniform(0, 6.28))
    pitch = np.where(voiced & ~silent, 440 * 2 ** ((tune - 69) / 12), 0)
    level = gaussian_filter1d(np.where(silent, 0, level), 0.012 / STEP)

    bins = shape.shape[1]
    hertz = np.arange(bins) / (bins - 1) * RATE / 2
    if body != 1:
        # A larger body moves every resonance down.
        wanted = np.minimum(np.arange(bins) / body, bins - 1.001)
        base = wanted.astype(int)
        part = wanted - base
        shape = shape[:, base] * (1 - part) + shape[:, base + 1] * part
        air = air[:, base] * (1 - part) + air[:, base + 1] * part
    ring = 10 ** ((edge * np.exp(-((hertz - 2900) / 900) ** 2) + edge * 0.45 * np.exp(-((hertz - 1500) / 700) ** 2)) / 10)
    # The vocoder takes no spectrum of nought.
    shape = np.maximum(shape * ring * (level[:, None] ** 2), 1e-12)
    sung = pyworld.synthesize(pitch, np.ascontiguousarray(shape), np.ascontiguousarray(np.clip(air, 1e-6, 1)), RATE, STEP * 1000)
    return sung, origin + late, [(origin + second, sound) for second, sound in mouth]


def place(track, samples, second, gain, rate=44100):
    """Adds a line sung at 24 kHz to a track at 44.1 kHz."""
    whole = resample_poly(samples, 147, 80) * gain
    first = int(round(second * rate))
    begin = max(0, -first)
    end = min(len(whole), len(track) - first)
    if end > begin:
        track[first + begin:first + end] += whole[begin:end]


def third(note, lift):
    """The note of D minor two steps over this one."""
    scale = [0, 2, 3, 5, 7, 8, 10]
    from_tonic = note - 62 - lift
    octave, step = divmod(from_tonic, 12)
    place_ = min(range(7), key=lambda i: abs(scale[i] - step))
    up = place_ + 2
    return 62 + lift + 12 * (octave + up // 7) + scale[up % 7]
