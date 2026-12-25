#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy>=2.0"]
# ///
"""Makes the sounds of the Rally demo out of numbers: `DemoAssets/rally/*.wav`.

    scripts/make-rally-audio.py            writes them all and prints what each one measures
    scripts/make-rally-audio.py --out DIR  writes them somewhere else

Nothing is recorded or downloaded, and the seed is fixed, so a run gives the same sounds again.

**Every loop is a whole period.** Noise is a random spectrum turned into sound, tones have a whole number of waves, an
engine loop has a whole number of engine cycles, and filters act on the spectrum. All of that goes round, so the last
sample runs into the first and no loop needs a fade.

The mixer has no filter, so what a cabin does to a sound is in the file: the engine comes as heard inside and outside,
and the road as a low and a high part that the mix weighs differently. Loops are levelled to one loudness and single
sounds to one peak, so the volumes in `RallyHud/Audio.luau` are the mix and nothing else is.
"""

import argparse
import pathlib
import wave
import zlib

import numpy as np

RATE = 48000
SEED = 4207
LOOP_RMS = 10 ** (-20 / 20)
PEAK = 10 ** (-3 / 20)
# Silence behind a single sound. The game leaves the voice running and turns it down in here.
TAIL_SECONDS = 0.4

# Samples in one engine cycle (two turns of the crank) and cycles in the loop. `Audio.luau` has the same first numbers.
BANDS = ((5120, 16), (2160, 32), (1280, 48), (832, 64))


def frequencies(length):
    return np.fft.rfftfreq(length, 1 / RATE)


def shaped(spectrum, shape, length):
    return np.fft.irfft(spectrum * shape, length)


def lowpass(f, corner, order=1):
    return 1 / np.sqrt(1 + (f / corner) ** (2 * order))


def highpass(f, corner, order=1):
    return lowpass(corner, np.maximum(f, 1e-3), order)


def peak_at(f, centre, quality, gain):
    """One plus a hump of `gain` round `centre`."""
    ratio = np.maximum(f, 1e-3) / centre
    return 1 + gain / (1 + (quality * (ratio - 1 / ratio)) ** 2)


def noise(rng, length, shape):
    """Noise that goes round, of a mean square of one before `shape` in the band it leaves."""
    count = length // 2 + 1
    spectrum = rng.normal(size=count) + 1j * rng.normal(size=count)
    spectrum[0] = 0
    out = shaped(spectrum, shape(frequencies(length)), length)
    return out / np.sqrt(np.mean(out**2))


def sway(rng, length, fastest, depth):
    """A slow wander round one that goes round too."""
    f = frequencies(length)
    count = len(f)
    spectrum = (rng.normal(size=count) + 1j * rng.normal(size=count)) * (f > 0) * (f <= fastest)
    out = np.fft.irfft(spectrum, length)
    return 1 + depth * out / max(np.sqrt(np.mean(out**2)), 1e-12)


def add_round(out, at, piece):
    index = (int(at) + np.arange(len(piece))) % len(out)
    np.add.at(out, index, piece)


def engine(rng, samples, cycles, load, inside):
    """A four cylinder engine with a turbo at steady revs: one push of gas for each firing, down a pipe, with the hiss of
    the flow riding on the pushes and the valve gear over it."""
    length = samples * cycles
    f = frequencies(length)
    firing = 4 * RATE / samples

    # No two cylinders are alike, which gives the half orders that make it an engine and not a tone.
    strength = np.array([1.0, 0.66, 1.24, 0.84])
    early = np.array([0.0, 0.021, -0.016, 0.012])
    count = 4 * cycles
    cylinder = np.arange(count) % 4
    wander = 0.006 if load else 0.011
    times = (np.arange(count) / 4 + early[cylinder] + wander * rng.normal(size=count)) * samples / RATE
    pushes = strength[cylinder] * (1 + (0.09 if load else 0.22) * rng.normal(size=count))
    spectrum = np.zeros(len(f), complex)
    for time, push in zip(times, pushes):
        spectrum += push * np.exp(-2j * np.pi * f * time)

    # The push itself: steep under load, soft when the throttle is shut.
    corner = (420 + 3.0 * firing) if load else (260 + 1.6 * firing)
    pulse = 1 / (1 + 1j * f / corner) ** 2 * (1j * f / (1j * f + 150)) ** 1.5
    # Down 3.1 m of pipe with hot gas and part of the way back, then the box at its end.
    back = 2 * 3.1 / 540
    pipe = 1 / (1 + 0.42 * np.exp(-2j * np.pi * f * back) * lowpass(f, 700))
    box = peak_at(f, 165, 1.8, 0.9) * peak_at(f, 480, 2.2, 0.7) * peak_at(f, 1250, 2.0, 0.6)
    gas = np.fft.irfft(spectrum * pulse * pipe * box, length)
    gas /= np.sqrt(np.mean(gas**2))
    if load:
        gas = np.tanh(0.75 * gas + 0.12)
        gas -= np.mean(gas)
        gas /= np.sqrt(np.mean(gas**2))

    # Gas rushes most just after a valve opens.
    rush = np.abs(np.fft.irfft(spectrum / (1 + 1j * f / (1.3 * firing)) ** 2, length))
    rush /= np.mean(rush)
    hiss = noise(rng, length, lambda f: highpass(f, 500, 1) * lowpass(f, 2600, 2)) * (0.35 + 0.65 * rush)

    # Eight valves and their gear, light and regular.
    ticks = np.zeros(length)
    shut = np.exp(-np.arange(260) / 55)
    for index in range(8 * cycles):
        centre = 2300 + 700 * ((index * 5) % 8) / 8
        piece = shut * np.sin(2 * np.pi * centre * np.arange(260) / RATE)
        add_round(ticks, (index / 8 + 0.002 * rng.normal()) * samples, piece * (0.7 + 0.3 * ((index * 3) % 4) / 3))
    ticks /= np.sqrt(np.mean(ticks**2))

    if inside:
        # Through the floor and the bulkhead: a boom, then the box and the timing gear close by, little on top.
        out = gas + (0.22 if load else 0.10) * hiss + (0.16 if load else 0.2) * ticks
        cabin = (
            peak_at(f, 74, 2.5, 0.8)
            * peak_at(f, 330, 2.0, 0.6)
            * peak_at(f, 610, 2.5, 0.5)
            * highpass(f, 42, 2)
            * (0.88 * lowpass(f, 680, 1.5) + 0.12 * lowpass(f, 3400, 2))
        )
    else:
        out = gas + (0.26 if load else 0.12) * hiss + 0.03 * ticks
        cabin = highpass(f, 55, 1) * peak_at(f, 900, 1.0, 0.5) * lowpass(f, 5200, 2)
    return shaped(np.fft.rfft(out), cabin, length)


def whine(rng, base, length):
    """Straight cut teeth: a mesh tone and its multiples, with the shaft's turn as sidebands."""
    t = np.arange(length) / RATE
    out = np.zeros(length)
    for multiple, level in ((1, 1.0), (2, 0.42), (3, 0.16)):
        for side, share in ((0, 1.0), (-1, 0.22), (1, 0.27), (-2, 0.08), (2, 0.1)):
            out += level * share * np.sin(2 * np.pi * (base * multiple + 20 * side) * t + rng.uniform(0, 2 * np.pi))
    return out + 0.25 * noise(rng, length, lambda f: np.exp(-(((f - base) / 130) ** 2)))


def turbo(rng, length):
    narrow = noise(rng, length, lambda f: np.exp(-(((f - 3000) / 22) ** 2)))
    second = noise(rng, length, lambda f: np.exp(-(((f - 6000) / 60) ** 2)))
    air = noise(rng, length, lambda f: highpass(f, 1800, 2) * lowpass(f, 6500, 2))
    return narrow + 0.2 * second + 0.55 * air


def road_low(rng, length):
    hum = noise(rng, length, lambda f: np.exp(-(((f - 210) / 45) ** 2)))
    rumble = noise(rng, length, lambda f: highpass(f, 35, 2) * lowpass(f, 120, 1) * lowpass(f, 420, 2))
    return (rumble + 0.28 * hum) * sway(rng, length, 3, 0.06)


def road_wet(rng, length):
    """Water torn off the tread, brightest from 1.5 to 5 kHz."""
    spray = noise(rng, length, lambda f: highpass(f, 900, 1) * lowpass(f, 5200, 1.5) * peak_at(f, 2100, 0.9, 0.7))
    return spray * sway(rng, length, 6, 0.07)


def skid(rng, length):
    """A tyre on wet asphalt scrubs and hisses more than it sings."""
    scrub = noise(rng, length, lambda f: highpass(f, 180, 2) * lowpass(f, 900, 2) * peak_at(f, 540, 5, 2.2))
    slide = noise(rng, length, lambda f: highpass(f, 1400, 1) * lowpass(f, 4800, 2))
    # A little song that wanders, in a whole number of waves.
    drift = np.cumsum(sway(rng, length, 5, 0.5) - 1)
    drift -= np.linspace(0, drift[-1], length)
    waves = round(690 * length / RATE)
    turn = 2 * np.pi * waves * np.arange(length) / length + 2 * np.pi * 26 * drift / RATE
    song = np.sin(turn) + 0.45 * np.sin(2 * turn + 0.7) + 0.2 * np.sin(3 * turn + 1.9)
    song *= np.clip(sway(rng, length, 9, 0.45), 0, 2)
    return (scrub + 0.5 * slide) * np.clip(sway(rng, length, 14, 0.16), 0.3, 2) + 0.3 * song


def hits(rng, length, each_second, low, high, decay_low, decay_high, spread):
    """Many small knocks at random, each a short ring of its own."""
    out = np.zeros(length)
    for _ in range(int(each_second * length / RATE)):
        decay = rng.uniform(decay_low, decay_high) * RATE
        time = np.arange(int(decay * 6))
        pitch = np.exp(rng.uniform(np.log(low), np.log(high)))
        ring = np.exp(-time / decay) * np.sin(2 * np.pi * pitch * time / RATE) * np.minimum(time / 6, 1)
        add_round(out, rng.uniform(0, length), ring * np.exp(spread * rng.normal()))
    return out / np.sqrt(np.mean(out**2))


def gravel(rng, length):
    stones = hits(rng, length, 900, 900, 5200, 0.0008, 0.004, 0.7)
    knocks = hits(rng, length, 45, 160, 520, 0.006, 0.016, 0.5)
    ground = noise(rng, length, lambda f: highpass(f, 45, 2) * lowpass(f, 260, 1) * lowpass(f, 3000, 1))
    return 0.75 * stones + 0.55 * knocks + 0.7 * ground


def grass(rng, length):
    blades = noise(rng, length, lambda f: highpass(f, 500, 1) * lowpass(f, 3800, 1)) * np.clip(
        sway(rng, length, 24, 0.35), 0.2, 3
    )
    soil = noise(rng, length, lambda f: highpass(f, 35, 2) * lowpass(f, 95, 1.5)) * np.clip(sway(rng, length, 9, 0.3), 0.2, 3)
    return 0.6 * blades + 0.9 * soil


def wind(rng, length):
    """Two sides that share their low end, as round a body."""
    middle = noise(rng, length, lambda f: highpass(f, 60, 1) * lowpass(f, 260, 1))
    sides = [noise(rng, length, lambda f: highpass(f, 200, 1) * lowpass(f, 900, 1) * peak_at(f, 620, 1.6, 0.5)) for _ in range(2)]
    gust = sway(rng, length, 1.5, 0.09)
    return np.stack([(0.75 * middle + 0.6 * side) * gust for side in sides], 1)


def rain_roof(rng, length):
    """Drops on a thin steel roof over the driver's head."""
    both = hits(rng, length, 90, 300, 1100, 0.004, 0.013, 0.55)
    out = []
    for _ in range(2):
        drops = hits(rng, length, 260, 350, 2400, 0.002, 0.010, 0.55)
        bed = noise(rng, length, lambda f: highpass(f, 250, 1) * lowpass(f, 1500, 1.5))
        out.append(0.7 * drops + 0.45 * both + 0.5 * bed)
    return np.stack(out, 1)


def rain_open(rng, length):
    out = []
    for _ in range(2):
        bed = noise(rng, length, lambda f: highpass(f, 700, 1) * lowpass(f, 6500, 1))
        drops = hits(rng, length, 420, 1800, 7000, 0.0006, 0.002, 0.7)
        out.append(bed + 0.4 * drops)
    return np.stack(out, 1)


# --- single sounds: they start and end in silence -----------------------------------------------


def burst(rng, seconds, shape):
    length = int(seconds * RATE)
    return noise(rng, length, shape), np.arange(length) / RATE


def swell(t, attack, decay):
    return np.minimum(t / attack, 1) * np.exp(-np.maximum(t - attack, 0) / decay)


def shift(rng):
    """Out of one pair of dogs and into the next, 55 ms later and harder."""
    grain, t = burst(rng, 0.36, lambda f: highpass(f, 300, 1) * lowpass(f, 2600, 2))
    out = np.zeros(len(t))
    for start, level in ((0.0, 0.45), (0.055, 1.0)):
        since = np.maximum(t - start, 0) * (t >= start)
        on = t >= start
        thud = np.sin(2 * np.pi * (74 * since + 2.2 * (1 - np.exp(-since / 0.02)))) * swell(since, 0.002, 0.055)
        clack = sum(
            gain * np.sin(2 * np.pi * pitch * since) * swell(since, 0.0008, decay)
            for pitch, gain, decay in ((640, 0.34, 0.018), (1130, 0.24, 0.012), (1890, 0.13, 0.007))
        )
        out += on * level * (thud + clack + 0.22 * grain * swell(since, 0.001, 0.012))
    return out


def pop(rng, pitch, decay):
    """Unburnt fuel going off in the hot pipe: a crack, a thump, and the pipe ringing after."""
    crack, t = burst(rng, 0.42, lambda f: highpass(f, 350, 1) * lowpass(f, 3400, 1))
    rumble, _ = burst(rng, 0.42, lambda f: highpass(f, 60, 2) * lowpass(f, 420, 1.5))
    thump = np.sin(2 * np.pi * (pitch * t + 1.4 * (1 - np.exp(-t / 0.012)))) * swell(t, 0.0012, decay)
    out = 0.9 * thump + 0.7 * crack * swell(t, 0.0006, 0.013) + 0.5 * rumble * swell(t, 0.004, decay * 1.5)
    for echo, level in ((0.0115, -0.4), (0.023, 0.18)):
        late = int(echo * RATE)
        out[late:] += level * out[:-late]
    return np.tanh(1.3 * out)


def flutter(rng, first, last, seconds):
    """Air beating back through the wheel of the compressor, slower and weaker as the pressure goes."""
    air, t = burst(rng, seconds, lambda f: highpass(f, 550, 2) * lowpass(f, 2600, 2) * peak_at(f, 1150, 1.6, 1.1))
    rate = last + (first - last) * np.exp(-t / (seconds * 0.45))
    beat = np.cumsum(rate) / RATE
    gate = (0.5 - 0.5 * np.cos(2 * np.pi * beat)) ** 1.7
    return air * gate * swell(t, 0.02, seconds * 0.34)


def splash(rng, decay, colour):
    """Water thrown up into a wheel arch."""
    body, t = burst(rng, 0.62, lambda f: highpass(f, 120, 1) * lowpass(f, 700, 1.5))
    spray, _ = burst(rng, 0.62, lambda f: highpass(f, colour, 1) * lowpass(f, 5000, 1.5))
    drops = hits(rng, len(t), 260, 700, 3500, 0.0015, 0.005, 0.6)
    return (
        body * swell(t, 0.012, decay * 0.55)
        + 0.6 * spray * swell(t, 0.02, decay)
        + 0.3 * drops * swell(t, 0.09, decay * 1.1)
    )


def wiper(rng):
    """One stroke of the blade: rubber over wet glass, fastest in the middle, and a soft knock where it turns."""
    rub, t = burst(rng, 0.62, lambda f: highpass(f, 260, 1) * lowpass(f, 1500, 2) * peak_at(f, 480, 3, 1.4))
    speed = np.sin(np.pi * np.minimum(t / 0.6, 1))
    knock = np.sin(2 * np.pi * 105 * t) * swell(t, 0.004, 0.022)
    return 0.42 * rub * speed**1.4 + 0.5 * knock


def struck_sign(rng, pitch, sheet):
    """A sign run down: a dull thump on the car's nose, and its sheet metal clattering as it goes over the car."""
    grain, t = burst(rng, 0.6, lambda f: highpass(f, 90, 1) * lowpass(f, 520, 1.5))
    thump = np.sin(2 * np.pi * (pitch * t + 1.6 * (1 - np.exp(-t / 0.014)))) * swell(t, 0.0015, 0.062)
    panel = sum(
        gain * np.sin(2 * np.pi * pitch * ratio * t + rng.uniform(0, 6)) * swell(t, 0.0015, decay)
        for ratio, gain, decay in ((2.3, 0.4, 0.045), (3.7, 0.24, 0.03), (5.9, 0.12, 0.018))
    )
    # A thin sheet rings at pitches that do not belong together, and each blow finds it held another way.
    rattle = np.zeros(len(t))
    at, gap, level = 0.012, 0.047, 1.0
    while at < 0.45:
        since = np.maximum(t - at, 0) * (t >= at)
        for ratio in (1.0, 1.59, 2.14, 2.83, 3.46, 4.31):
            tone = sheet * ratio * rng.uniform(0.985, 1.015)
            ring = np.sin(2 * np.pi * tone * since) * swell(since, 0.0008, 0.034 / ratio**0.6)
            rattle += (t >= at) * level * rng.uniform(0.3, 1) / ratio * ring
        at += gap * rng.uniform(0.6, 1.4)
        gap *= 0.96
        level *= rng.uniform(0.66, 0.92)
    return thump + panel + 0.55 * grain * swell(t, 0.002, 0.04) + 0.8 * rattle


def struck_post(rng):
    """A thin post: a knock and the crack of its foot, with little weight behind it."""
    crack, t = burst(rng, 0.26, lambda f: highpass(f, 500, 1) * lowpass(f, 2400, 2))
    knock = sum(
        gain * np.sin(2 * np.pi * pitch * t) * swell(t, 0.001, decay)
        for pitch, gain, decay in ((128, 0.8, 0.03), (236, 1.0, 0.022), (447, 0.45, 0.013), (905, 0.18, 0.007))
    )
    return knock + 0.4 * crack * (swell(t, 0.0008, 0.009) + 0.35 * (t > 0.021) * swell(np.maximum(t - 0.021, 0), 0.001, 0.012))


# --- writing ------------------------------------------------------------------------------------


def write(path, samples):
    data = np.round(np.clip(samples, -1, 1) * 32767).astype("<i2")
    with wave.open(str(path), "wb") as out:
        out.setnchannels(1 if data.ndim == 1 else data.shape[1])
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(data.tobytes())


def looped(samples):
    samples = samples - np.mean(samples, 0)
    samples = samples * LOOP_RMS / np.sqrt(np.mean(samples**2))
    # A rare high drop is rounded off rather than the whole loop turned down for it.
    knee = 0.7
    over = np.abs(samples) > knee
    samples[over] = np.sign(samples[over]) * (knee + (1 - knee) * np.tanh((np.abs(samples[over]) - knee) / (1 - knee)))
    return samples


def single(samples):
    """From silence to silence, with the quiet tail the game turns the voice down in."""
    fade = int(0.03 * RATE)
    samples = samples.copy()
    samples[-fade:] *= 0.5 + 0.5 * np.cos(np.pi * np.arange(fade) / fade)
    samples[:24] *= np.arange(24) / 24
    samples *= PEAK / np.max(np.abs(samples))
    return np.concatenate([samples, np.zeros(int(TAIL_SECONDS * RATE))])


def sounds():
    """Each name with what makes it, given its own random numbers so that one can change without the rest."""
    for band, (samples, cycles) in enumerate(BANDS, 1):
        for load, state in ((True, "load"), (False, "coast")):
            for inside, place in ((True, "in"), (False, "out")):
                yield (
                    f"engine-{place}-{state}-{band}",
                    looped,
                    lambda rng, s=samples, c=cycles, l=load, i=inside: engine(rng, s, c, l, i),
                )
    second = RATE
    yield "whine", looped, lambda rng: whine(rng, 800, second)
    yield "turbo", looped, lambda rng: turbo(rng, second)
    yield "road-low", looped, lambda rng: road_low(rng, 3 * second)
    yield "road-wet", looped, lambda rng: road_wet(rng, 3 * second)
    yield "skid", looped, lambda rng: skid(rng, 3 * second)
    yield "gravel", looped, lambda rng: gravel(rng, 5 * second // 2)
    yield "grass", looped, lambda rng: grass(rng, 5 * second // 2)
    yield "wind", looped, lambda rng: wind(rng, 3 * second)
    yield "rain-roof", looped, lambda rng: rain_roof(rng, 3 * second)
    yield "rain-open", looped, lambda rng: rain_open(rng, 5 * second // 2)
    yield "shift", single, shift
    yield "pop-1", single, lambda rng: pop(rng, 92, 0.05)
    yield "pop-2", single, lambda rng: pop(rng, 118, 0.038)
    yield "pop-3", single, lambda rng: pop(rng, 80, 0.062)
    yield "flutter-1", single, lambda rng: flutter(rng, 27, 13, 0.62)
    yield "flutter-2", single, lambda rng: flutter(rng, 31, 16, 0.48)
    yield "splash-1", single, lambda rng: splash(rng, 0.17, 1300)
    yield "splash-2", single, lambda rng: splash(rng, 0.13, 1800)
    yield "wiper", single, wiper
    yield "sign-1", single, lambda rng: struck_sign(rng, 71, 610)
    yield "sign-2", single, lambda rng: struck_sign(rng, 64, 540)
    yield "post", single, struck_post


def main():
    audio = pathlib.Path(__file__).resolve().parent.parent / "DemoAssets/rally"
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--out", type=pathlib.Path, default=audio)
    out = parser.parse_args().out
    out.mkdir(parents=True, exist_ok=True)
    total = 0
    print(f"{'sound':<22}{'seconds':>8}{'peak dB':>9}{'rms dB':>8}{'seam':>7}")
    for name, finish, make in sounds():
        samples = finish(make(np.random.default_rng([SEED, zlib.crc32(name.encode())])))
        path = out / f"{name}.wav"
        write(path, samples)
        total += path.stat().st_size
        # The step over the seam against the largest step elsewhere: past one, it can be heard.
        steps = np.abs(np.diff(samples, axis=0))
        seam = np.max(np.abs(samples[0] - samples[-1])) / np.max(steps)
        level = 20 * np.log10(np.sqrt(np.mean(samples**2)))
        print(f"{name:<22}{len(samples) / RATE:>8.2f}{20 * np.log10(np.max(np.abs(samples))):>9.1f}{level:>8.1f}{seam:>7.2f}")
    print(f"{total / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
