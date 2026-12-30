"""The music of the short show: 96 beats a minute, first beat at 0.625 s, 36 bars.

    uv run --with numpy --with scipy source/music/overture.py
"""
from band import CHORDS, Band, bell, cymbal, drum, horn, pitch, rise, snare, strings

# Bars, their chords, and how much plays: 1 pad and bells, 2 with bass and tune, 3 with drums, 4 all.
SCORE = (
    [("Dm", 1), ("Bb", 1), ("F", 1), ("C", 1)]
    + [("Dm", 2), ("Bb", 2), ("F", 2), ("C", 2), ("Dm", 2), ("Bb", 2), ("Gm", 2), ("A", 2)]
    + [("Dm", 3), ("Bb", 3), ("F", 3), ("C", 3), ("Dm", 3), ("Bb", 3), ("Gm", 3), ("A", 3)]
    + [("Bb", 1), ("C", 1), ("Dm", 1), ("A", 1)]
    + [("Dm", 4), ("Bb", 4), ("F", 4), ("C", 4), ("Dm", 4), ("Bb", 4), ("Gm", 4), ("A", 4)]
    + [("Bb", 4), ("C", 4), ("D", 5), ("D", 0)]
)
# The tune over four bars: beat, note, beats long.
TUNE = [(0, "A4", 2), (2, "D5", 1), (3, "E5", 1), (4, "F5", 3), (7, "E5", 1), (8, "C5", 2), (10, "A4", 1), (11, "C5", 1), (12, "G4", 3), (15, "A4", 1)]
REPLY = [(0, "A4", 2), (2, "D5", 1), (3, "E5", 1), (4, "F5", 2), (6, "G5", 1), (7, "F5", 1), (8, "D5", 2), (10, "Bb4", 2), (12, "C#5", 2), (14, "E5", 2)]


def play(band):
    put, BEAT = band.put, band.beat
    for bar, (chord, full) in enumerate(SCORE):
        at, notes = bar * 4, CHORDS[chord]
        if full == 0:
            continue
        long = 8 if full == 5 else 4
        for index, note in enumerate(notes):
            put(strings(pitch(note), long * BEAT, 0.6 + 0.15 * full), at, 0.05 + 0.012 * full, (index - 1.5) * 0.35, 0.5)
        if full != 5:
            steps = [notes[1], notes[2], notes[3], notes[2]] * 2
            for index, note in enumerate(steps):
                put(bell(pitch(note) * 2, 1.6), at + index * 0.5, 0.05 if full < 3 else 0.035, 0.5 if index % 2 else -0.5, 0.6)
        if full >= 2:
            for beat in (0, 2) if full == 2 else (0, 1.5, 2, 3.5) if full < 5 else (0,):
                put(strings(pitch(notes[0]) / (2 if pitch(notes[0]) > 90 else 1), (1.6 if full == 2 else 0.5) * BEAT, 0.5), at + beat, 0.16, 0, 0.15)
        if full >= 3:
            for beat in (0, 2, 2.5) if full == 3 else (0, 1.5, 2, 2.75) if full == 4 else (0,):
                put(drum(), at + beat, 0.34, 0, 0.2)
            if full < 5:
                for beat in (1, 3):
                    put(snare(), at + beat, 0.17, 0.1, 0.35)
        if full == 5 or (full >= 3 and bar % 4 == 0):
            put(cymbal(), at, 0.10 if full < 5 else 0.16, -0.2, 0.4)
        if bar in (11, 23, 33):
            put(rise(2 * BEAT), at + 2, 0.12, 0, 0.5)
            for index in range(8):
                put(drum(74, 0.5), at + 2 + index * 0.25, 0.06 + 0.025 * index, 0, 0.3)
    for start, tune, tone in ((4, TUNE, 1), (8, REPLY, 1), (12, TUNE, 2), (16, REPLY, 2), (24, TUNE, 3), (28, REPLY, 3)):
        for beat, note, beats in tune:
            when, long = start * 4 + beat, beats * BEAT * 0.94
            if tone == 1:
                put(strings(pitch(note), long, 1.3), when, 0.13, 0.15, 0.6)
            else:
                put(horn(pitch(note) / 2, long), when, 0.085, -0.2, 0.5)
            if tone >= 2:
                put(strings(pitch(note), long, 1.5), when, 0.10, 0.25, 0.5)
            if tone == 3:
                put(strings(pitch(note) * 2, long, 1.5), when, 0.06, -0.3, 0.6)
    for beat, note, beats in ((128, "D5", 2), (130, "F5", 2), (132, "E5", 2), (134, "G5", 2), (136, "F#5", 7)):
        put(horn(pitch(note) / 2, beats * BEAT), beat, 0.10, 0, 0.5)
        put(strings(pitch(note), beats * BEAT, 1.6), beat, 0.13, 0.1, 0.6)
    put(drum(38, 3), 136, 0.6, 0, 0.5)


if __name__ == "__main__":
    band = Band(96, 0.625, 36, 4.5)
    play(band)
    band.finish("Overture", "Night Field Overture", "overture.mp3")
