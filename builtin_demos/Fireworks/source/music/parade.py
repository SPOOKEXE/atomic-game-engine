"""The music of the long show, in seven acts: 112 beats a minute, first beat at 0.8 s, 84 bars.

    uv run --with numpy --with scipy source/music/parade.py

`libraries/FireworkShow/Parade.luau` is written to these acts, so a bar moved here moves there.
"""
from functools import cache

from band import CHORDS, Band, bell, clock, cymbal, drum, horn, pitch, pluck, rise, snare, strings
import numpy as np

# Each act: its first bar, and a chord a bar.
DUSK, COLOURS, DANCE, GOLD, STORM, HUSH, FINALE = 0, 8, 24, 36, 48, 60, 64
SCORE = [
    (DUSK, "Dm Dm Bb Bb F F C A"),
    (COLOURS, "Dm Bb F C Dm Bb Gm A Dm Bb F C Dm Bb Gm A"),
    (DANCE, "Dm C Bb A Dm C Bb A Gm Dm A Dm"),
    (GOLD, "F C Dm Bb F C Bb C F A Dm Bb"),
    (STORM, "Dm Dm Bb Bb Gm Gm A A Dm Bb Gm A"),
    (HUSH, "Bb C Dm A"),
    (FINALE, "D A Bm G D A G A D A Bm G D A G A Bb C D D"),
]
# Tunes, as notes with their beats after them.
MARCH = "A4 1.5 D5 .5 F5 2 F5 1 E5 1 D5 2 C5 1.5 F5 .5 A5 2 G5 1 F5 .5 E5 .5 C5 2 A4 1.5 D5 .5 F5 1 A5 1 Bb5 1.5 A5 .5 G5 1 F5 1 G5 1 Bb5 1 D5 2 E5 1.5 C#5 .5 A4 2"
BRIGHT = "A4 1.5 D5 .5 F#5 2 E5 1.5 C#5 .5 E5 2 D5 1.5 F#5 .5 B5 2 A5 1 G5 .5 F#5 .5 D5 2 A4 1.5 D5 .5 F#5 1 A5 1 C#6 1.5 B5 .5 A5 2 B5 1 A5 1 G5 1 D5 1 E5 2 A5 2"
JIG = "D5 .5 E5 .5 F5 .5 D5 .5 A5 1 F5 1 E5 .5 F5 .5 G5 .5 E5 .5 C5 2 D5 .5 C5 .5 D5 .5 F5 .5 Bb5 1 A5 1 G5 .5 F5 .5 E5 .5 D5 .5 C#5 2"
JIG_END = "G5 1 Bb5 1 D6 1 Bb5 1 A5 1.5 F5 .5 D5 2 E5 .5 F5 .5 E5 .5 D5 .5 C#5 1 E5 1 D5 3"
SONG = "A5 3 C6 1 G5 3 E5 1 F5 2 A5 2 D5 2 F5 2 C6 3 A5 1 G5 2 C6 2 Bb5 2 D6 2 C6 4 A5 2 C6 2 C#6 2 E6 2 D6 3 A5 1 Bb5 4"
STABS = "D4 1.5 D4 .5 F4 1 A4 1 A4 3 G4 1 F4 1.5 D4 .5 Bb3 2 D4 4 G4 1.5 G4 .5 Bb4 1 D5 1 D5 3 C5 1 A4 1.5 E4 .5 C#4 2 E4 2 A4 2"

# The same note is played many times, and is costly to make.
strings, horn, bell, pluck = cache(strings), cache(horn), cache(bell), cache(pluck)


def tune(band, start, notes, voices, up=1.0):
    """Plays a tune from a bar on, with every voice given as sound(hz, seconds), loudness, side."""
    beat, words = start * 4, notes.split()
    for note, long in zip(words[::2], map(float, words[1::2])):
        for sound, loud, side in voices:
            band.put(sound(pitch(note) * up, long * band.beat * 0.94), beat, loud, side, 0.55)
        beat += long


def pad(band, bar, chord, loud, bright, bars=1):
    for index, note in enumerate(CHORDS[chord]):
        band.put(strings(pitch(note), bars * 4 * band.beat, bright), bar * 4, loud, (index - 1.5) * 0.4, 0.5)


def root(chord):
    hz = pitch(CHORDS[chord][0])
    return hz / 2 if hz > 90 else hz


def roll(band, beat, beats, loud, hz=74):
    """Drums that come closer, up to `beat + beats`."""
    count = int(beats * 4)
    for index in range(count):
        band.put(drum(hz, 0.5), beat + index / 4, loud * (0.25 + 0.75 * index / count), 0, 0.35)
    band.put(rise(beats * band.beat), beat, loud * 0.9, 0, 0.5)


def beat_bar(band, bar, kicks, snares, loud):
    for at in kicks:
        band.put(drum(), bar * 4 + at, 0.34 * loud, 0, 0.2)
    for at in snares:
        band.put(snare(), bar * 4 + at, 0.17 * loud, 0.12, 0.35)


def arpeggio(band, bar, chord, sound, loud, step=0.5, up=2):
    notes = [pitch(note) * up for note in CHORDS[chord]]
    order = [0, 1, 2, 3, 2, 1, 3, 2]
    for index in range(int(4 / step)):
        band.put(sound(notes[order[index % 8]]), bar * 4 + index * step, loud, 0.5 if index % 2 else -0.5, 0.55)


def play(band):
    acts = [(start, chords.split()) for start, chords in SCORE]
    chime = lambda hz: bell(hz, 1.7)
    for start, chords in acts:
        for index, chord in enumerate(chords):
            bar, more = start + index, index / len(chords)
            low_hz = root(chord)
            if start == DUSK:
                pad(band, bar, chord, 0.045 + 0.02 * more, 0.6)
                arpeggio(band, bar, chord, chime, 0.05, 1 if index < 4 else 0.5)
            elif start == COLOURS:
                full = index >= 8
                pad(band, bar, chord, 0.07 if full else 0.055, 1.0 if full else 0.8)
                arpeggio(band, bar, chord, chime if not full else pluck, 0.04 if not full else 0.07)
                for at in (0, 1.5, 2, 3.5):
                    band.put(strings(low_hz, 0.5 * band.beat, 0.5), bar * 4 + at, 0.15, 0, 0.15)
                beat_bar(band, bar, (0, 2) if not full else (0, 1.5, 2), () if not full else (1, 3), 0.8)
            elif start == DANCE:
                pad(band, bar, chord, 0.035, 0.8)
                for half in range(8):
                    # The bass on the beat, the chord between.
                    if half % 2 == 0:
                        band.put(pluck(low_hz * 2, 0.6), bar * 4 + half / 2, 0.2, -0.1, 0.25)
                    else:
                        for side, note in enumerate(CHORDS[chord][1:]):
                            band.put(pluck(pitch(note) * 2, 0.4), bar * 4 + half / 2, 0.075, (side - 1) * 0.5, 0.35)
                beat_bar(band, bar, (0, 2), (1, 1.75, 3) if index % 2 else (1, 3), 0.7)
            elif start == GOLD:
                pad(band, bar, chord, 0.085, 0.9 + 0.5 * more)
                arpeggio(band, bar, chord, chime, 0.03)
                band.put(strings(low_hz, 3.6 * band.beat, 0.5), bar * 4, 0.13, 0, 0.3)
                if index % 4 == 0:
                    band.put(cymbal(), bar * 4, 0.05, -0.2, 0.5)
            elif start == STORM:
                pad(band, bar, chord, 0.06, 1.1)
                for step in range(16):
                    note = low_hz * (2 if step % 8 in (3, 6) else 1) * 2
                    band.put(strings(note, 0.2 * band.beat, 1.0), bar * 4 + step / 4, 0.13 if step % 4 == 0 else 0.09, 0.2 if step % 2 else -0.2, 0.2)
                beat_bar(band, bar, (0, 0.75, 1.5, 2, 2.75, 3.5), (1, 3), 1.0)
            elif start == HUSH:
                pad(band, bar, chord, 0.04, 0.5)
                arpeggio(band, bar, chord, chime, 0.055, 1)
            elif index < 18:
                full = 1 if index >= 8 else 0
                pad(band, bar, chord, 0.09 + 0.02 * full, 1.3)
                arpeggio(band, bar, chord, chime, 0.035)
                for at in (0, 1.5, 2, 3.5):
                    band.put(strings(low_hz, 0.5 * band.beat, 0.6), bar * 4 + at, 0.17, 0, 0.15)
                beat_bar(band, bar, (0, 1.5, 2, 2.75) if full else (0, 1.5, 2), (1, 3), 1.0)
                if index % 4 == 0:
                    band.put(cymbal(), bar * 4, 0.12, -0.2, 0.4)
    high_strings = lambda hz, s: strings(hz, s, 1.5)
    octave = lambda hz, s: strings(hz * 2, s, 1.4)
    brass = lambda hz, s: horn(hz / 2, s)
    tune(band, COLOURS, MARCH, [(high_strings, 0.13, 0.15)])
    tune(band, COLOURS + 8, MARCH, [(brass, 0.09, -0.2), (high_strings, 0.10, 0.25)])
    flute = lambda hz, s: bell(hz, 1.2)
    tune(band, DANCE, JIG, [(flute, 0.09, 0.2), (high_strings, 0.09, 0.1)])
    tune(band, DANCE + 4, JIG, [(flute, 0.09, 0.2), (high_strings, 0.10, 0.1), (brass, 0.06, -0.3)])
    tune(band, DANCE + 8, JIG_END, [(high_strings, 0.12, 0.1), (brass, 0.08, -0.3)])
    tune(band, GOLD, SONG, [(high_strings, 0.13, 0.15), (lambda hz, s: strings(hz / 2, s, 1.0), 0.09, -0.3)])
    tune(band, STORM, STABS, [(horn, 0.11, -0.15), (lambda hz, s: horn(hz / 2, s), 0.09, 0.2)])
    tune(band, STORM + 8, "D5 2 F5 2 F5 2 D5 2 G5 2 Bb5 2 A5 1 G5 1 E5 1 C#5 1", [(brass, 0.12, -0.1), (high_strings, 0.12, 0.2)])
    tune(band, HUSH, "D6 2 F6 2 E6 2 C6 2 D6 4 A5 2", [(lambda hz, s: bell(hz, 2.6), 0.07, 0.1)])
    tune(band, FINALE, BRIGHT, [(brass, 0.10, -0.2), (high_strings, 0.13, 0.2)])
    tune(band, FINALE + 8, BRIGHT, [(brass, 0.12, -0.2), (high_strings, 0.14, 0.2), (octave, 0.07, -0.3)])
    tune(band, FINALE + 16, "F5 2 Bb5 2 G5 2 C6 2 D6 7", [(brass, 0.14, -0.1), (high_strings, 0.15, 0.1), (octave, 0.07, 0)])
    # What leads from one act into the next, and the blow each begins with.
    for start, beats, loud in ((COLOURS, 2, 0.12), (COLOURS + 8, 2, 0.16), (DANCE, 2, 0.14), (GOLD, 2, 0.12), (STORM, 4, 0.2), (FINALE, 2, 0.3), (FINALE + 8, 2, 0.24), (FINALE + 16, 2, 0.24), (FINALE + 18, 4, 0.3)):
        roll(band, start * 4 - beats, beats, loud)
    for start, loud in ((COLOURS + 8, 0.4), (GOLD, 0.45), (STORM, 0.6), (HUSH, 0.5), (FINALE, 0.6), (FINALE + 8, 0.6), (FINALE + 16, 0.5), (FINALE + 18, 0.8)):
        band.put(drum(40, 2.6), start * 4, loud, 0, 0.5)
        band.put(cymbal(4), start * 4, 0.12, 0.2, 0.5)
    # The last chord.
    pad(band, FINALE + 18, "D", 0.13, 1.5, 2)
    t = clock(9 * band.beat)
    band.put(np.sin(2 * np.pi * pitch("D2") * t) * np.exp(-t * 0.5), (FINALE + 18) * 4, 0.25, 0, 0.3)


if __name__ == "__main__":
    band = Band(112, 0.8, 84, 5)
    play(band)
    band.finish("Parade", "Midnight Parade", "parade.mp3")
