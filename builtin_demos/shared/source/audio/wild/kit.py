"""Building blocks of the wild sounds: noise on a circle, struck modes, bubbles, a voice that sings, the open air."""
import zlib

import numpy as np
from scipy.signal import butter, fftconvolve, resample_poly, sosfilt

RATE = 48000


def seeded(name):
    return np.random.default_rng(zlib.crc32(name.encode()))


def count(seconds):
    return int(round(seconds * RATE))


def times(n):
    return np.arange(n) / RATE


def unit(x):
    return x / max(np.abs(x).max(), 1e-12)


def bump(f, middle, octaves):
    """A smooth band round a frequency, its width in octaves."""
    return np.exp(-0.5 * (np.log2(np.maximum(f, 1.0) / middle) / (octaves / 2)) ** 2)


def band(x, low, high, order=2):
    if low:
        x = sosfilt(butter(order, low, "high", fs=RATE, output="sos"), x)
    return sosfilt(butter(order, high, fs=RATE, output="sos"), x) if high else x


def per_octave(f):
    """Makes a band's gain mean its loudness an octave, as the ear counts, and not a hertz."""
    return np.sqrt(1000 / np.maximum(f, 20.0))


def circle_noise(rng, n, shape):
    """Noise of a given spectrum that repeats after n samples without a seam."""
    f = np.fft.rfftfreq(n, 1 / RATE)
    x = np.fft.irfft((rng.normal(size=f.size) + 1j * rng.normal(size=f.size)) * shape(f) * per_octave(f), n)
    return x / np.sqrt(np.mean(x**2))


def slow(rng, n, low, high, fastest, tilt=0.8):
    """A smooth random curve from low to high that ends where it began; `fastest` is its most turns a file."""
    turn = 2 * np.pi * np.arange(n) / n
    x = sum(rng.normal() / k**tilt * np.sin(k * turn + rng.uniform(0, 2 * np.pi)) for k in range(1, fastest + 1))
    return low + (high - low) * (x - x.min()) / (x.max() - x.min())


def moving_noise(rng, n, shape, hop=480, circle=True):
    """Noise whose spectrum moves: shape(where 0..1, frequencies) for each short frame, laid over the last."""
    size = 4 * hop
    f = np.fft.rfftfreq(size, 1 / RATE)
    window, tilt = np.hanning(size + 1)[:size], per_octave(f)
    out = np.zeros(n + size)
    for start in range(0, n, hop):
        spectrum = (rng.normal(size=f.size) + 1j * rng.normal(size=f.size)) * shape(start / n, f) * tilt
        out[start : start + size] += np.fft.irfft(spectrum, size) * window
    if circle:
        out[:size] += out[n : n + size]
    return out[:n] / np.sqrt(np.mean(out[:n] ** 2))


def put(out, x, at, gain=1.0, circle=False):
    """Lays x over out from sample `at`; on a circle what runs over the end comes in at the start."""
    at = int(at)
    if circle:
        while x.size:
            at %= out.size
            piece = x[: out.size - at]
            out[at : at + piece.size] += gain * piece
            x, at = x[piece.size :], 0
    elif at < out.size:
        out[at : at + x.size] += gain * x[: out.size - at]


def ring(n, freqs, amps, t60s, phases=0.0):
    """Struck modes: each a sine that dies by 60 dB in its own time."""
    t = times(n)[:, None]
    freqs, amps, t60s = np.atleast_1d(freqs), np.atleast_1d(amps), np.atleast_1d(t60s)
    return (amps * np.sin(2 * np.pi * freqs * t + phases) * np.exp(-6.91 * t / t60s)).sum(axis=1)


def contact(rng, seconds, bright):
    """A short rough touch: noise under a fast curve, dull or bright."""
    n = max(count(seconds), 8)
    t = np.arange(n) / n
    x = rng.normal(size=n) * np.sin(np.pi * np.minimum(t * 6, 1) / 2) * np.exp(-5 * t)
    return band(np.concatenate([x, np.zeros(256)]), 0, min(bright, 20000))


def bubbles(rng, n, rate, low, high, circle=True, moments=None):
    """Air caught under water: each bubble rings at its own size's note, climbs a little as it nears the surface and is
    gone in some thirty turns. Small ones are many, big ones few and loud."""
    out = np.zeros(n)
    k = rng.poisson(rate * n / RATE) if moments is None else len(moments)
    moments = rng.uniform(0, n, k) if moments is None else np.asarray(moments) * RATE
    freqs = np.exp(np.log(low) + (np.log(high) - np.log(low)) * rng.beta(1.3, 1.7, k))
    for at, hertz in zip(moments, freqs):
        life = rng.uniform(9, 26) / hertz
        t = times(count(min(4 * life, 0.12)))
        climb = rng.uniform(0, 0.22) / life
        x = np.sin(2 * np.pi * hertz * (t + climb * t * t / 2)) * np.exp(-t / life) * np.minimum(t * hertz / 1.5, 1)
        put(out, x, at, rng.lognormal(-0.7, 0.75) * (low / hertz) ** 0.3, circle)
    return out


def ticks(rng, n, moments, gains, low, high, longest=0.004, circle=False):
    """A crowd of dry touches: leaf on leaf, grain on grain, twig on twig."""
    out = np.zeros(n)
    bank = []
    for _ in range(48):
        middle = np.exp(rng.uniform(np.log(low), np.log(high)))
        size = count(rng.uniform(0.25, 1) * longest) + 8
        t = np.arange(size) / size
        x = rng.normal(size=size) * np.exp(-6 * t) * np.minimum(t * 12, 1)
        bank.append(unit(band(np.concatenate([x, np.zeros(200)]), middle / 1.5, min(middle * 1.6, 21000), 1)))
    for at, gain in zip(moments, gains):
        put(out, bank[rng.integers(48)], at * RATE, gain, circle)
    return out


def curve(points, n):
    """Straight lines through (where 0..1, value), their corners rounded over 3 ms."""
    where, value = zip(*points)
    x = np.interp(np.linspace(0, 1, n), where, value)
    size = min(count(0.003), max(n // 8, 1))
    return np.convolve(np.pad(x, size, "edge"), np.hanning(size + 2)[1:-1] / np.hanning(size + 2).sum(), "same")[size : size + n]


def note(rng, seconds, pitch, loud=((0, 0), (0.15, 1), (0.7, 0.8), (1, 0)), over=(0.06, 0.015), shake=(0, 0), rough=0.012, breath=0.015):
    """One syllable of a bird. `pitch` and `loud` are lines through (where, value), hertz and level; `over` the overtones;
    `shake` (hertz, depth) a vibrato. A real throat is never steady, so the pitch wanders by `rough` and some air leaks."""
    n = count(seconds)
    hertz = np.exp(curve([(w, np.log(p)) for w, p in pitch], n))
    wander = band(rng.normal(size=n + 4000), 0, 90, 1)[4000:]
    hertz *= 1 + rough * wander / max(np.std(wander), 1e-9) * 0.35
    if shake[1]:
        hertz *= 1 + shake[1] * np.sin(2 * np.pi * shake[0] * times(n) + rng.uniform(0, 6.28))
    turn = 2 * np.pi * np.cumsum(hertz) / RATE
    x = np.sin(turn)
    for k, gain in enumerate(over, 2):
        x += gain * np.sin(k * turn + rng.uniform(0, 6.28)) * (hertz * k < 20000)
    air = band(rng.normal(size=n), 0.6 * hertz.min(), min(1.7 * hertz.max(), 20000), 1)
    level = np.maximum(curve(loud, n), 0)
    edge = min(count(0.002), n // 4)
    level[:edge] *= np.linspace(0, 1, edge)
    level[-edge:] *= np.linspace(1, 0, edge)
    return (x + breath * air / max(np.std(air), 1e-9)) * level


def voice(rng, seconds, pitch, formants, loud, rough=0.0, growl=0.0, breath=0.1, partials=40, shake=(0, 0)):
    """A throat with overtones shaped by a mouth: crow, gull, owl, fog horn. `growl` splits every second pulse."""
    n = count(seconds)
    hertz = np.exp(curve([(w, np.log(p)) for w, p in pitch], n))
    wander = band(rng.normal(size=n + 4000), 0, 60, 1)[4000:]
    jitter = band(rng.normal(size=n + 4000), 0, 700, 1)[4000:]
    hertz *= 1 + rough * (0.4 * wander / np.std(wander) + jitter / np.std(jitter))
    if shake[1]:
        hertz *= 1 + shake[1] * np.sin(2 * np.pi * shake[0] * times(n))
    turn = 2 * np.pi * np.cumsum(hertz) / RATE

    def mouth(f):
        return sum(g * bump(f, m, w) for m, w, g in formants) + 0.01

    x = np.zeros(n)
    for k in range(1, partials + 1):
        gain = mouth(hertz * k) * (hertz * k < 18000) / k**0.25
        x += gain * np.sin(k * turn)
        if growl:
            x += growl * mouth(hertz * (k - 0.5)) / k**0.25 * np.sin((k - 0.5) * turn + 1.0)
    f = np.fft.rfftfreq(n, 1 / RATE)
    air = np.fft.irfft(np.fft.rfft(rng.normal(size=n)) * mouth(f), n)
    x = x / np.std(x) + breath * air / np.std(air)
    level = np.maximum(curve(loud, n), 0)
    edge = min(count(0.004), n // 4)
    level[:edge] *= np.linspace(0, 1, edge)
    level[-edge:] *= np.linspace(1, 0, edge)
    return x * level


def phrase(parts, tail=0.0):
    """Lays (start second, sound, gain) one over another and leaves `tail` seconds after the last."""
    out = np.zeros(max(count(at) + x.size for at, x, _ in parts) + count(tail))
    for at, x, gain in parts:
        put(out, x, count(at), gain)
    return out


def _air(name, seconds, t60, late, holes):
    """What trees and ground send back: separate echoes off trunks, thinning, the highest notes lost first."""
    rng = seeded(name)
    n = count(seconds)
    out = np.zeros(n)
    for low, high, factor in [(200, 900, 1.25), (900, 3000, 1.0), (3000, 8000, 0.6), (8000, 16000, 0.3)]:
        at = late + rng.exponential(t60 * factor / 5, holes)
        x = np.zeros(n)
        for moment, sign in zip(at, rng.choice([-1, 1], holes)):
            put(x, np.array([sign * rng.uniform(0.3, 1)]), moment * RATE, np.exp(-6.91 * moment / (t60 * factor)))
        out += band(x, low, high, 1)
    return out / np.sqrt(np.sum(out**2))


AIR = {"wood": _air("wood", 1.5, 1.5, 0.012, 1500), "open": _air("open", 0.7, 0.8, 0.02, 260), "boards": _air("boards", 0.3, 0.32, 0.002, 900)}


def outdoors(x, where="wood", wet=0.25):
    return x + wet * fftconvolve(x, AIR[where])[: x.size]


def loudness(x, circle=False):
    """LUFS of a mono file without gating (ITU-R BS.1770 weighting at 48 kHz). Loops are weighed as circles."""
    y = sosfilt([[1.53512485958697, -2.69169618940638, 1.19839281085285, 1, -1.69065929318241, 0.73248077421585],
                 [1, -2, 1, 1, -1.99004745483398, 0.99007225036621]], np.concatenate([x, x]) if circle else x)
    return -0.691 + 10 * np.log10(np.mean(y[-x.size :] ** 2) + 1e-14)


def loudest(x, seconds=0.1):
    """The loudest `seconds` of a one-shot, in LUFS: what a short sound is as loud as."""
    size = count(seconds)
    x = np.concatenate([x, np.zeros(size)])
    y = sosfilt([[1.53512485958697, -2.69169618940638, 1.19839281085285, 1, -1.69065929318241, 0.73248077421585],
                 [1, -2, 1, 1, -1.99004745483398, 0.99007225036621]], x) ** 2
    total = np.concatenate([[0], np.cumsum(y)])
    return -0.691 + 10 * np.log10(((total[size:] - total[:-size]) / size).max() + 1e-14)


def true_peak(x):
    padded = np.concatenate([x[-64:], x, x[:64]])
    return np.abs(resample_poly(padded, 4, 1)).max()
