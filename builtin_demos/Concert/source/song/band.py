# The players: guitars, bass, drums, orchestra, organ and crowd, all made from plain waves and noise with numpy.
#
# Each function gives a stereo track of the whole song (2, samples). Nothing here is a recording.
import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import butter, fftconvolve, lfilter, resample_poly, sosfilt

import score

RATE = 44100
COUNT = int((96 * score.BAR + score.TAIL) * RATE)
BEAT = score.BEAT


def _filter(x, kind, hertz, order=2):
    return sosfilt(butter(order, hertz, kind, fs=RATE, output="sos"), x)


def _bell(x, hertz, gain, width=1.0):
    """A bell of `gain` dB, after the audio equaliser cookbook of R. Bristow-Johnson."""
    a = 10 ** (gain / 40)
    w = 2 * np.pi * hertz / RATE
    alpha = np.sin(w) / (2 * width)
    b = np.array([1 + alpha * a, -2 * np.cos(w), 1 - alpha * a])
    c = np.array([1 + alpha / a, -2 * np.cos(w), 1 - alpha / a])
    return lfilter(b / c[0], c / c[0], x)


def _hz(note):
    return 440 * 2 ** ((np.asarray(note, float) - 69) / 12)


def _put(track, sound, second):
    first = int(second * RATE)
    if first < 0:
        sound, first = sound[-first:], 0
    end = min(len(track), first + len(sound))
    if end > first:
        track[first:end] += sound[:end - first]


def _section(bar):
    for name, kind, first, bars in score.SECTIONS:
        if first <= bar < first + bars:
            return name, kind, bar - first, bars
    raise ValueError(bar)


# --- strings under gain ----------------------------------------------------------------------------------------------

def _pluck(note, seconds, random, bright, damp):
    """A plucked string: noise that goes round a delay as long as the wave, a little duller each time."""
    period = RATE / _hz(note)
    whole = int(period - 0.5)
    part = period - 0.5 - whole
    count = int(seconds * RATE)
    burst = np.zeros(count)
    noise = random.uniform(-1, 1, whole + 1)
    noise = lfilter([bright], [1, -(1 - bright)], noise)
    # The pick sits near the bridge: it leaves out what has a node there.
    pick = max(1, int(whole * 0.13))
    noise = noise - 0.9 * np.roll(noise, pick)
    burst[:len(noise)] = noise[:count]
    keep = np.exp(-damp * period / RATE)
    a = np.zeros(whole + 3)
    a[0] = 1
    a[whole] -= keep * 0.5 * (1 - part)
    a[whole + 1] -= keep * 0.5
    a[whole + 2] -= keep * 0.5 * part
    return lfilter([1], a, burst)


def _amp(x, gain, tight=110, top=5000):
    """A high gain head and a closed cabinet with four twelve inch speakers."""
    x = _filter(x, "highpass", tight, 2)
    x = _bell(x, 850, 7, 0.7)
    x = x / (np.sqrt(np.mean(x[np.abs(x) > 1e-4] ** 2)) + 1e-9) if np.any(np.abs(x) > 1e-4) else x
    x = resample_poly(x, 2, 1)
    x = np.tanh(x * gain * 0.5 + 0.12)
    x = lfilter([1, -1], [1, -0.995], x)
    x = np.tanh(x * 3.2)
    x = resample_poly(x, 1, 2)
    x = _filter(x, "highpass", 85, 2)
    x = _bell(x, 125, 3.5, 1.1)
    x = _bell(x, 430, -4.5, 0.9)
    x = _bell(x, 1700, 2.0, 1.0)
    x = _bell(x, 3100, 4.0, 1.4)
    x = _filter(x, "lowpass", top, 4)
    return _filter(x, "lowpass", top * 1.35, 2)


# What the right hand does in a bar: (beat, beats, muted) for each stroke.
GALLOP = [(b + o, l, True) for b in range(4) for o, l in ((0, .5), (.5, .25), (.75, .25))]
MARCH = [(0, 1.0, False), (1, .5, True), (1.5, .5, True), (2, .5, False), (2.5, .5, True), (3, .5, True), (3.5, .5, True)]
OPEN = [(0, 1.5, False), (1.5, .5, False), (2, 1.5, False), (3.5, .5, False)]
EIGHTHS = [(b * .5, .5, b % 4 != 0) for b in range(8)]
SIXTEENTHS = [(b * .25, .25, True) for b in range(16)]
HELD = [(0, 4.0, False)]


def _strokes(bar):
    """The pattern of the rhythm guitars in a bar, or nothing."""
    name, kind, at, bars = _section(bar)
    if name == "Watch":
        return HELD if at == 6 else (SIXTEENTHS if at == 7 else [])
    if name in ("Fanfare", "Return"):
        return GALLOP if at % 4 != 3 else MARCH
    if name == "Verse":
        if at < 8:
            return GALLOP if at % 2 == 0 else MARCH
        return GALLOP if at % 4 != 3 else OPEN
    if name == "Fires":
        return EIGHTHS if at < 6 else SIXTEENTHS
    if name in ("Chorus", "Last chorus"):
        return OPEN if at % 4 != 3 else EIGHTHS
    if name == "Solo":
        return GALLOP
    if name == "Lights":
        return HELD if at == 6 else (SIXTEENTHS if at == 7 else [])
    return HELD if at in (0, 1) else ([(0, 12.0, False)] if at == 2 else [])


def rhythm_guitars():
    """Four takes of the same part, two on each side."""
    out = np.zeros((2, COUNT))
    for take, (pan, gain, tight) in enumerate([(-1, 1.0, 110), (1, 1.0, 110), (-0.72, 0.6, 150), (0.72, 0.6, 150)]):
        random = np.random.default_rng(100 + take)
        track = np.zeros(COUNT)
        for bar in range(96):
            root, _, fifth = score.chord(bar)
            for beat, length, muted in _strokes(bar):
                begin = (bar * 4 + beat) * BEAT + random.normal(0, 0.0035) + 0.004
                seconds = length * BEAT
                damp = 26 if muted else 1.1
                strength = (0.82 if muted else 1.0) * random.uniform(0.92, 1.05)
                stroke = np.zeros(int((seconds + 0.03) * RATE))
                for order, note in enumerate((root, fifth, root + 12)):
                    if muted and order == 2:
                        continue
                    string = _pluck(note + random.normal(0, 0.025), seconds + 0.03, random, 0.35 if muted else 0.7, damp)
                    late = int(order * 0.0022 * RATE)
                    stroke[late:] += string[:len(stroke) - late] * (1, .8, .6)[order]
                fade = int(0.02 * RATE)
                stroke[-fade:] *= np.linspace(1, 0, fade)
                _put(track, stroke * strength, begin)
        loud = _amp(track, 9 if take < 2 else 6, tight, 4900 if take < 2 else 4300)
        # A muted string thumps the cabinet, and silence between strokes is silent.
        gate = gaussian_filter1d(np.minimum(1, np.abs(track[::16]) * 60), 40)
        loud *= np.minimum(1, np.interp(np.arange(COUNT), np.arange(len(gate)) * 16, gate) * 2)
        out[0] += loud * gain * np.sqrt((1 - pan) / 2)
        out[1] += loud * gain * np.sqrt((1 + pan) / 2)
    return out


def _lead(lines, seed, vibrato=0.35, drive=5):
    """A singing guitar: a rich wave through the same amplifier, with glides, vibrato and a pick."""
    random = np.random.default_rng(seed)
    pitch, level, pick = np.zeros(COUNT), np.zeros(COUNT), np.zeros(COUNT)
    before = None
    for beat, beats, note in lines:
        a, b = int(beat * BEAT * RATE), min(COUNT, int((beat + beats) * BEAT * RATE))
        t = np.arange(b - a) / RATE
        bend = -1.8 * np.exp(-t / 0.05) if beats >= 1.5 else -0.4 * np.exp(-t / 0.015)
        wave = np.clip((t - 0.22) / 0.3, 0, 1) * vibrato * np.sin(2 * np.pi * 5.7 * t)
        pitch[a:b] = note + bend + wave + random.normal(0, 0.02)
        shape = np.minimum(1, t / 0.004) * (0.75 + 0.25 * np.exp(-t / 0.3))
        shape *= np.clip((beats * BEAT - t) / 0.012, 0, 1) ** 0.5
        level[a:b] = shape
        tick = min(b - a, int(0.012 * RATE))
        pick[a:a + tick] = random.normal(0, 1, tick) * np.exp(-np.arange(tick) / (0.003 * RATE))
        before = note
    phase = np.cumsum(_hz(pitch) / RATE)
    wave = np.zeros(COUNT)
    for partial in range(1, 14):
        wave += np.sin(2 * np.pi * partial * phase) / partial ** 0.9 * np.sin(np.pi * partial * 0.27)
    sound = _amp((wave * 0.8 + pick * 0.5) * level, drive, 180, 5600) * np.sqrt(np.clip(level, 0, 1))
    return sound


def _delay(x, seconds, feedback, count=5):
    out = x.copy()
    step = int(seconds * RATE)
    for index in range(1, count):
        out[step * index:] += x[:len(x) - step * index] * feedback ** index
    return out


def _harmony(lines):
    """The same tune two steps of the scale higher."""
    from voice import third
    return [(beat, beats, third(note, score.LIFT if beat >= score.LIFT_BAR * 4 else 0)) for beat, beats, note in lines]


def lead_guitars():
    start = score.START
    hook = score.notes(score.HOOK, start["Fanfare"]) + score.notes(score.HOOK[4:], start["Return"])
    solo = score.notes(score.SOLO_LINES, start["Solo"])
    # Behind the last chorus the fanfare comes back over the voices.
    last = [(b, l, n + score.LIFT) for b, l, n in score.notes(score.HOOK, start["Last chorus"] + 8)]
    low = _lead(hook, 1) + 0.55 * _lead(last, 3)
    high = _lead(_harmony(hook), 2) + 0.55 * _lead(_harmony(last), 4)
    alone = _lead(solo, 5, 0.45, 7)
    beat = [n for n in solo if n[0] >= (start["Solo"] + 4) * 4 and n[0] < (start["Solo"] + 6) * 4]
    pair = _lead(_harmony(beat), 6, 0.4, 6)
    echo = _delay(alone + 0.8 * pair, 0.75 * BEAT, 0.3)
    return np.stack([low * 0.95 + high * 0.35 + echo * 0.9, low * 0.35 + high * 0.95 + alone * 0.85 + pair * 0.9])


def bass():
    random = np.random.default_rng(9)
    track = np.zeros(COUNT)
    for bar in range(96):
        root, _, _ = score.chord(bar)
        for beat, length, muted in _strokes(bar):
            seconds = length * BEAT
            sound = _pluck(root - 12 if root > 41 else root, seconds + 0.02, random, 0.55, 6 if muted else 1.0)
            sound[-400:] *= np.linspace(1, 0, 400)
            _put(track, sound, (bar * 4 + beat) * BEAT)
    track /= np.abs(track).max()
    low = _filter(track, "lowpass", 220, 2)
    teeth = _filter(np.tanh(_filter(track, "highpass", 300) * 22), "lowpass", 3200, 2)
    out = np.tanh(low * 4.5) * 0.8 + teeth * 0.3
    return np.stack([out, out])


# --- drums -----------------------------------------------------------------------------------------------------------

def _kick(random):
    t = np.arange(int(0.42 * RATE)) / RATE
    fall = 48 + 150 * np.exp(-t / 0.018) + 500 * np.exp(-t / 0.003)
    body = np.sin(2 * np.pi * np.cumsum(fall) / RATE) * np.exp(-t / 0.13)
    click = _filter(random.normal(0, 1, len(t)), "bandpass", [2600, 6500]) * np.exp(-t / 0.005)
    return np.tanh(body * 1.9) + click * 0.9


def _snare(random, tight=1.0):
    t = np.arange(int(0.45 * RATE)) / RATE
    skin = np.sin(2 * np.pi * (188 * t + 1.6 * (1 - np.exp(-t / 0.012)))) * np.exp(-t / 0.075)
    skin += 0.55 * np.sin(2 * np.pi * 331 * t) * np.exp(-t / 0.05)
    wires = random.normal(0, 1, len(t))
    wires = _filter(wires, "bandpass", [1500, 9500]) * np.exp(-t / (0.11 * tight))
    crack = _filter(random.normal(0, 1, len(t)), "highpass", 2500) * np.exp(-t / 0.008)
    return np.tanh(skin * 1.3 + wires * 1.05 + crack * 0.8)


def _tom(random, hertz):
    t = np.arange(int(0.6 * RATE)) / RATE
    fall = hertz * (1 + 0.45 * np.exp(-t / 0.03))
    body = np.sin(2 * np.pi * np.cumsum(fall) / RATE) * np.exp(-t / 0.2)
    stick = _filter(random.normal(0, 1, len(t)), "bandpass", [1200, 5000]) * np.exp(-t / 0.01)
    return np.tanh(body * 1.7) + stick * 0.4


def _cymbal(random, seconds, dark, first=0.0):
    """A plate of many tones that do not fit together, and noise."""
    t = np.arange(int(seconds * 3 * RATE)) / RATE
    tones = np.zeros(len(t))
    for _ in range(46):
        hertz = 10 ** random.uniform(np.log10(480 if dark else 2300), np.log10(13500))
        tones += np.sin(2 * np.pi * hertz * t + random.uniform(0, 6.28)) * np.exp(-t / (seconds * random.uniform(0.4, 1.2)))
    noise = random.normal(0, 1, len(t)) * np.exp(-t / (seconds * 0.7)) * 2.6
    sound = _filter(tones * 0.45 + noise, "highpass", 900 if dark else 5500)
    return sound / np.abs(sound).max() * np.minimum(1, t / (first + 1e-4))


def drum_hits():
    """(beat, what, strength) for every stroke. The drummer of the show plays these too."""
    hits = []
    add = lambda beat, what, strength=1.0: hits.append((round(beat, 4), what, strength))
    for bar in range(96):
        name, kind, at, bars = _section(bar)
        b = bar * 4.0
        last = at == bars - 1
        if name == "Watch":
            # A lone march: ruffs that grow, and deep drums from the third bar on.
            grow = 0.35 + 0.65 * at / 8
            for step in (0, .75, 1, 1.5, 2, 2.25, 2.5, 2.75, 3, 3.5):
                add(b + step, "snare", grow * (0.8 if step in (0, 2) else 0.42))
            if at >= 2:
                add(b, "floor", 0.9 * grow)
                add(b + 2, "floor", 0.7 * grow)
            if at == 6:
                add(b, "crash", 0.8)
            if at == 7:
                hits[:] = [h for h in hits if h[0] < b]
                for step in range(16):
                    add(b + step * .25, ("snare", "tom", "tom", "floor")[step // 4], 0.6 + step / 40)
                    if step % 2 == 0:
                        add(b + step * .25, "kick", 0.9)
            continue
        if name == "End":
            if at < 2:
                add(b, "crash"); add(b, "kick"); add(b, "snare")
                for step in range(4, 16):
                    add(b + step * .25, ("tom", "floor", "snare")[step // 4 - 1], 0.8)
            elif at == 2:
                for step in range(32):
                    add(b + step * .25, "crash" if step % 8 == 0 else "ride", 0.5 + 0.3 * (step % 8 == 0))
                    add(b + step * .25, "kick", 0.7)
            else:
                add(b + 3.5, "snare", 0.8); add(b + 3.75, "snare", 0.9)
                add(b + 4, "crash"); add(b + 4, "kick"); add(b + 4, "snare"); add(b + 4, "floor")
            continue
        if name == "Lights":
            add(b, "kick", 0.8); add(b + 2, "kick", 0.7)
            if at >= 4:
                for step in range(8):
                    add(b + step * .5, "floor", 0.3 + 0.08 * at)
            if at == 7:
                for step in range(16):
                    add(b + step * .25, "snare", 0.35 + step / 24)
            continue
        if name == "Fires":
            for step in range(8):
                add(b + step * .5, "floor" if step % 2 == 0 else "tom", 0.7)
            add(b, "kick"); add(b + 2, "kick")
            add(b + 3, "snare", 0.95)
            if at % 2 == 0:
                add(b, "crash", 0.75)
            if at >= 6:
                for step in range(16):
                    add(b + step * .25, "snare" if at == 7 else "kick", 0.45 + step / 32)
            continue
        fast = kind in ("Chorus", "Finale", "Solo")
        for step in range(16):
            if fast:
                if step % 2 == 0 or kind == "Finale" or at % 4 == 3:
                    add(b + step * .25, "kick", 0.95 if step % 4 == 0 else 0.75)
            elif step % 4 != 1:
                add(b + step * .25, "kick", 0.95 if step % 4 == 0 else 0.7)
        if not (last and at >= 3):
            add(b + 1, "snare"); add(b + 3, "snare")
            for step in range(8):
                add(b + step * .5, "ride" if fast else "hat", 0.8 if step % 2 == 0 else 0.5)
        else:
            add(b + 1, "snare")
            for step, what in enumerate(("snare", "snare", "tom", "tom", "tom", "floor", "floor", "floor")):
                add(b + 2 + step * .25, what, 0.75 + step * .03)
        if at % (2 if kind == "Finale" else 4) == 0:
            add(b, "crash", 0.95)
    return sorted(hits)


def drums():
    random = np.random.default_rng(77)
    kinds = {
        "kick": ([_kick(random) for _ in range(3)], 1.05, 0.0),
        "snare": ([_snare(random) for _ in range(5)], 0.95, 0.05),
        "tom": ([_tom(random, h) for h in (165, 160)], 0.95, -0.35),
        "floor": ([_tom(random, h) for h in (92, 90)], 1.1, 0.45),
        "hat": ([_cymbal(random, 0.055, False) for _ in range(4)], 0.2, 0.5),
        "ride": ([_cymbal(random, 0.35, False) for _ in range(2)], 0.17, -0.5),
        "crash": ([_cymbal(random, 0.95, True) for _ in range(3)], 0.42, 0.0),
    }
    out = np.zeros((2, COUNT))
    side = 1
    for index, (beat, what, strength) in enumerate(drum_hits()):
        takes, gain, pan = kinds[what]
        if what == "crash":
            side = -side
            pan = 0.65 * side
        sound = takes[index % len(takes)] * gain * strength ** 1.3
        second = beat * BEAT + (random.normal(0, 0.0025) if what != "kick" else 0)
        _put(out[0], sound * np.sqrt((1 - pan) / 2) * 1.41, second)
        _put(out[1], sound * np.sqrt((1 + pan) / 2) * 1.41, second)
    return out


# --- orchestra, organ, people ----------------------------------------------------------------------------------------

def _saws(notes_, seconds, random, voices=5, spread=0.12):
    """A section of strings: many saws a little apart."""
    count = int(seconds * RATE)
    t = np.arange(count) / RATE
    out = np.zeros((2, count))
    for note in notes_:
        for voice in range(voices):
            hertz = _hz(note + random.normal(0, spread))
            phase = hertz * t + 0.02 * np.sin(2 * np.pi * random.uniform(4.5, 6) * t + random.uniform(0, 6)) + random.uniform()
            saw = 2 * (phase % 1) - 1
            pan = random.uniform(-0.9, 0.9)
            out[0] += saw * np.sqrt((1 - pan) / 2)
            out[1] += saw * np.sqrt((1 + pan) / 2)
    return out / voices


def orchestra():
    """Strings under everything that is large, brass with the fanfare."""
    random = np.random.default_rng(21)
    out = np.zeros((2, COUNT))
    for bar in range(96):
        name, kind, at, _ = _section(bar)
        level = {"Intro": 0.25 + 0.09 * at, "Riff": 0.5, "Verse": 0.0 if at < 8 else 0.4, "Build": 0.55 + 0.05 * at,
                 "Chorus": 0.75, "Solo": 0.5, "Break": 0.5, "Finale": 0.95, "Outro": 0.9}[kind]
        if level == 0:
            continue
        root, middle, fifth = score.chord(bar)
        seconds = score.BAR + 0.35 + (4 if bar == 95 else 0)
        chord = _saws((root + 12, fifth + 12, root + 24, middle + 24, fifth + 24), seconds, random)
        t = np.arange(chord.shape[1]) / RATE
        shape = np.minimum(1, t / 0.12) * np.clip((seconds - t) / 0.3, 0, 1)
        for ear in (0, 1):
            _put(out[ear], chord[ear] * shape * level * 0.3, bar * score.BAR)
    out = np.stack([_filter(_filter(ear, "lowpass", 4200), "highpass", 170) for ear in out])
    brass = np.zeros((2, COUNT))
    start = score.START
    tunes = score.notes(score.HOOK, start["Fanfare"]) + score.notes(score.HOOK[4:], start["Return"])
    tunes += [(b, l, n + 2) for b, l, n in score.notes(score.HOOK, start["Last chorus"])]
    tunes += [(b, l, n + 2) for b, l, n in score.notes(score.HOOK, start["Last chorus"] + 8)]
    for beat, beats, note in tunes:
        seconds = beats * BEAT
        horn = _saws((note - 12, note), seconds, random, 4, 0.05)
        t = np.arange(horn.shape[1]) / RATE
        shape = np.minimum(1, t / 0.03) * np.clip((seconds - t) / 0.04, 0, 1) * (0.8 + 0.2 * np.exp(-t / 0.1))
        for ear in (0, 1):
            _put(brass[ear], np.tanh(horn[ear] * 1.4) * shape, beat * BEAT)
    brass = np.stack([_bell(_filter(ear, "lowpass", 3000, 2), 900, 4) for ear in brass])
    return out + brass * 0.16


def organ():
    """A church organ for the watch, the lights and the end."""
    out = np.zeros(COUNT)
    for bar in range(96):
        name, _, at, _ = _section(bar)
        if name not in ("Watch", "Lights", "End"):
            continue
        root, middle, fifth = score.chord(bar)
        seconds = score.BAR + 0.12 + (4.5 if bar == 95 else 0)
        t = np.arange(int(seconds * RATE)) / RATE
        sound = np.zeros(len(t))
        for note, loud in ((root, 1), (root + 12, .7), (fifth + 12, .55), (middle + 24, .6), (fifth + 24, .4)):
            for stop, share in ((1, 1), (2, .6), (3, .25), (4, .4), (6, .14), (8, .16)):
                sound += loud * share * np.sin(2 * np.pi * _hz(note) * stop * t + stop)
        shape = np.minimum(1, t / 0.05) * np.clip((seconds - t) / 0.12, 0, 1)
        _put(out, sound * shape * (0.6 if name == "Lights" else 0.35 + 0.05 * at), bar * score.BAR)
    return np.stack([out, np.roll(out, 300)]) * 0.12


def siren():
    """A hand cranked siren over the first bars."""
    t = np.arange(int(8 * score.BAR * RATE)) / RATE
    out = np.zeros(COUNT)
    wind = np.interp(t, [0.4, 3.4, 4.6, 7.0, 8.4, 11.5, 14.5], [0, 1, 0.72, 1, 0.75, 1, 0.1])
    phase = np.cumsum(120 + 360 * wind) / RATE
    sound = np.tanh(3 * np.sin(2 * np.pi * phase)) * 0.6 + np.sin(4 * np.pi * phase) * 0.3
    sound *= np.clip(wind * 1.4, 0, 1) * np.clip((14.5 - t) / 3, 0, 1) * np.clip(t / 1.5, 0, 1)
    out[:len(sound)] = _filter(_filter(sound, "lowpass", 1900), "highpass", 250)
    return np.stack([out * 0.35, np.roll(out, 900) * 0.6])


# Where the crowd claps on every beat, and where it shouts on the second and fourth: section, first bar, bars.
CLAPS = [("Lights", 0, 7), ("Watch", 4, 3)]
SHOUTS = [("Fanfare", 0, 8), ("Return", 0, 4), ("Solo", 4, 3)]


def crowd():
    """Claps, and the wash of thousands of people, louder where the song is."""
    random = np.random.default_rng(5)
    out = np.zeros((2, COUNT))
    clap = _filter(random.normal(0, 1, 2600), "bandpass", [900, 3800]) * np.exp(-np.arange(2600) / 300)
    for name, first, bars in CLAPS:
        for beat in range(bars * 4):
            for ear in (0, 1):
                cloud = np.zeros(int(0.2 * RATE))
                for late in np.abs(random.normal(0.02, 0.022, 120)):
                    _put(cloud, clap * random.uniform(0.2, 1), late)
                _put(out[ear], cloud * 0.07, ((score.START[name] + first) * 4 + beat) * BEAT)
    level = np.zeros(COUNT)
    for name, kind, first, bars in score.SECTIONS:
        loud = {"Intro": .55, "Riff": .5, "Verse": .16, "Build": .3, "Chorus": .3, "Solo": .3, "Break": .5, "Finale": .4, "Outro": .8}[kind]
        level[int(first * score.BAR * RATE):] = loud
    level[int(96 * score.BAR * RATE):] = 1.0
    level = np.interp(np.arange(COUNT), np.arange(0, COUNT, 441), gaussian_filter1d(level[::441], 60))
    for ear in (0, 1):
        noise = random.normal(0, 1, COUNT)
        # Voices of a mass: noise through the vowels of many throats, that swells and falls.
        wash = sum(_filter(noise, "bandpass", band) * gain for band, gain in (([420, 900], 1.0), ([1000, 1700], .55), ([2300, 3300], .16)))
        tide = 1 + 0.9 * gaussian_filter1d(random.normal(0, 1, COUNT // 4410 + 2), 3)
        swell = np.interp(np.arange(COUNT), np.arange(len(tide)) * 4410, tide)
        out[ear] += wash * level * swell * 0.16
    whistles = [(random.uniform(0, COUNT / RATE - 2), random.uniform(1500, 2600)) for _ in range(26)]
    for second, hertz in whistles:
        t = np.arange(int(0.5 * RATE)) / RATE
        sound = np.sin(2 * np.pi * np.cumsum(hertz * (1 + 0.35 * np.sin(np.pi * t / 0.5))) / RATE) * np.sin(np.pi * t / 0.5) ** 2
        loud = level[int(second * RATE)] * 0.018
        ear = random.integers(0, 2)
        _put(out[ear], sound * loud, second)
    return out


def room(x, seconds, bright, seed, wet_low=250):
    """The space around: an early slap and a long tail."""
    random = np.random.default_rng(seed)
    count = int(seconds * 1.4 * RATE)
    t = np.arange(count) / RATE
    out = np.zeros_like(x)
    for ear in (0, 1):
        tail = random.normal(0, 1, count) * 10 ** (-3 * t / seconds) * np.minimum(1, t / 0.02)
        tail = _filter(_filter(tail, "lowpass", bright), "highpass", wet_low)
        for late, loud in ((0.023, .5), (0.041, .35), (0.067, .25)):
            tail[int((late + ear * 0.004) * RATE)] += loud * 25
        tail /= np.sqrt((tail ** 2).sum())
        out[ear] = fftconvolve(x[ear], tail)[:x.shape[1]]
    return out
