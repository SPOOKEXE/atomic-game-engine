# The song as notes: "Hold Till Morning", 96 bars of four beats in D minor. Words, tune and playing are our own.
#
# Everything here is data that `band.py` plays, `voice.py` sings and `make.py` writes into the song sheet of the demo.

BPM = 128.0
BEAT = 60.0 / BPM
BAR = 4 * BEAT
TAIL = 7.0

_STEP = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def midi(name):
    """`Bb3` to 58."""
    step = _STEP[name[0]]
    rest = name[1:]
    while rest[0] in "#b":
        step += 1 if rest[0] == "#" else -1
        rest = rest[1:]
    return 12 * (int(rest) + 1) + step


# name, kind for the show, first bar, bars. The kind is what the show reacts to.
SECTIONS = [
    ("Watch", "Intro", 0, 8),
    ("Fanfare", "Riff", 8, 8),
    ("Verse", "Verse", 16, 16),
    ("Fires", "Build", 32, 8),
    ("Chorus", "Chorus", 40, 16),
    ("Return", "Riff", 56, 4),
    ("Solo", "Solo", 60, 8),
    ("Lights", "Break", 68, 8),
    ("Last chorus", "Finale", 76, 16),
    ("End", "Outro", 92, 4),
]
START = {name: first for name, _, first, _ in SECTIONS}

# One chord for each bar: the root, and whether its third is major.
RIFF = ["Dm", "Bb", "F", "C", "Dm", "Bb", "Gm", "A"]
VERSE = ["Dm", "Dm", "Bb", "C", "Dm", "Dm", "Bb", "A", "F", "C", "Bb", "F", "Gm", "Dm", "Bb", "A"]
FIRES = ["Gm", "Gm", "Bb", "Bb", "C", "C", "A", "A"]
CHORUS = ["Dm", "Bb", "F", "C", "Gm", "Dm", "Bb", "A", "Dm", "Bb", "F", "C", "Gm", "A", "Dm", "Dm"]
SOLO = ["Dm", "Bb", "F", "C", "Gm", "Dm", "Bb", "A"]
CHORDS = (
    ["Dm", "Dm", "Bb", "Bb", "Gm", "Gm", "A", "A"]
    + RIFF + VERSE + FIRES + CHORUS + RIFF[4:] + SOLO + ["Dm", "Bb", "F", "C", "Gm", "Dm", "Bb", "A"]
    + CHORUS + ["Dm", "Bb", "Gm", "Dm"]
)
assert len(CHORDS) == 96
# The last chorus and the end are a whole tone up.
LIFT_BAR, LIFT = 76, 2


def chord(bar):
    """Midi numbers of root, third and fifth, the root between D2 and C#3."""
    name = CHORDS[bar]
    minor = name.endswith("m")
    root = _STEP[name[0]] + (-1 if "b" in name else 0)
    root = 36 + root if root >= 2 else 48 + root
    if bar >= LIFT_BAR:
        root += LIFT
    return root, root + (3 if minor else 4), root + 7


# The fanfare: note and beats, a bar in each line.
HOOK = [
    "A4 1.5 G4 .5 F4 1 A4 1",
    "Bb4 1.5 A4 .5 F4 2",
    "A4 1 C5 1 A4 1 F4 1",
    "G4 3 E4 1",
    "A4 1.5 G4 .5 F4 1 A4 1",
    "Bb4 1.5 A4 .5 F4 2",
    "G4 1 A4 1 Bb4 1 D5 1",
    "C#5 2 A4 2",
]


def notes(lines, first_bar):
    """(beat from the start of the song, beats long, midi)"""
    out = []
    for index, line in enumerate(lines):
        words = line.split()
        beat = (first_bar + index) * 4.0
        for name, length in zip(words[::2], words[1::2]):
            if name != "-":
                out.append((beat, float(length), midi(name)))
            beat += float(length)
    return out


def _run(names, length=0.25):
    return " ".join(f"{name} {length}" for name in names.split())


SOLO_LINES = [
    "D5 1.5 E5 .5 F5 1 A5 1",
    "Bb5 1 A5 .5 F5 .5 D5 2",
    _run("F5 E5 D5 C5 A4 C5 D5 F5 A5 G5 F5 E5 C5 E5 F5 G5"),
    _run("G5 F5 E5 D5 C5 E5 G5 C6 Bb5 A5 G5 F5 E5 F5 G5 A5"),
    "Bb5 1 D6 1.5 C6 .5 Bb5 1",
    "A5 2 F5 1 A5 1",
    _run("D5 F5 Bb5 D6 C6 Bb5 A5 Bb5 F5 Bb5 D6 F6 E6 D6 C6 Bb5"),
    _run("A5 C#6 E6 A6") + " A6 3",
]

# Words: bar in its section, how it is sung, the line, then note and beats for each syllable. A line marked `Gang` is
# shouted by everybody; `All` is the lead with the choir round him.
_V = "1 .5 .5 1 .5 .5 1 .5 .5 1.8"
_P = "1 .5 .5 1 .8"
_C = "1 .5 .5 1 1 1 .5 .5 1.8"
VERSE_WORDS = [
    (0, "Lead", "Steel in the rain and the night closing in!", "A3 A3 A3 D4 C4 A3 A3 G3 F3 A3", _V),
    (2, "Lead", "Mud on our hands when the drumming begins!", "F3 F3 G3 A3 A3 Bb3 C4 Bb3 A3 G3", _V),
    (4, "Lead", "Word from the tower no help on the way!", "A3 A3 A3 D4 C4 A3 A3 G3 F3 A3", _V),
    (6, "Lead", "We are the wall at the end of the day!", "F3 F3 G3 Bb3 Bb3 A3 G3 F3 G3 A3", _V),
    (8, "Lead", "One little lantern still burns on the hill!", "C4 C4 C4 C4 A3 C4 D4 C4 A3 G3", _V),
    (10, "Lead", "Count all the names of us standing here still!", "Bb3 Bb3 Bb3 D4 C4 Bb3 A3 Bb3 C4 A3", _V),
    (12, "Lead", "Far from our homes and a long way from dawn!", "Bb3 Bb3 A3 G3 G3 A3 Bb3 A3 G3 A3", _V),
    (14, "Lead", "Shoulder to shoulder we carry it on!", "D4 D4 D4 D4 C4 Bb3 A3 B3 C#4 E4", _V),
]
FIRES_WORDS = [
    (0, "Lead", "Light up the fires!", "D4 C4 Bb3 D4 D4", _P),
    (1, "Gang", "Light up the fires!", "D4 D4 D4 G4 D4", _P),
    (2, "Lead", "Stand to the wires!", "D4 C4 D4 F4 F4", _P),
    (3, "Gang", "Stand to the wires!", "D4 D4 D4 F4 F4", _P),
    (4, "Lead", "Louder than thunder!", "E4 D4 E4 G4 G4", _P),
    (5, "Gang", "Louder than thunder!", "E4 E4 E4 G4 G4", _P),
    (6, "Lead", "Never go under!", "E4 E4 C#4 E4 E4", _P),
    (7, "Gang", "Never go under!", "E4 E4 E4 A4 A4", _P),
]
CHORUS_WORDS = [
    (0, "All", "Hold till the morning hold till the sun!", "D4 E4 F4 A4 G4 F4 E4 F4 D4", _C),
    (2, "All", "Ten thousand voices sounding as one!", "C4 D4 E4 F4 F4 E4 F4 G4 E4", _C),
    (4, "All", "Carry the thunder carry the flame!", "G4 F4 E4 D4 G4 F4 E4 D4 F4", _C),
    (6, "All", "Hold till the morning shout out our name!", "D4 E4 F4 F4 F4 E4 F4 E4 C#4", _C),
    (8, "All", "Hold till the morning hold till the light!", "D4 E4 F4 A4 G4 F4 E4 F4 D4", _C),
    (10, "All", "Ten thousand torches burning tonight!", "C4 D4 E4 F4 F4 E4 F4 G4 E4", _C),
    (12, "All", "Never surrender never alone!", "G4 G4 F4 G4 A4 A4 G4 F4 E4", _C),
    (14, "All", "Hold till the morning carry us home!", "D4 E4 F4 A4 G4 F4 E4 C4 D4", _C),
]
BREAK_WORDS = [
    (0, "Crowd", "Hold till the morning hold till the sun!", "D4 E4 F4 A4 G4 F4 E4 F4 D4", _C),
    (2, "Crowd", "Ten thousand voices sounding as one!", "C4 D4 E4 F4 F4 E4 F4 G4 E4", _C),
    (4, "Crowd", "Carry the thunder carry the flame!", "G4 F4 E4 D4 G4 F4 E4 D4 F4", _C),
    (6, "Lead", "Hold till the morning carry us home!", "D4 E4 F4 F4 F4 E4 E4 F4 E4", _C),
]
END_WORDS = [(2, "All", "Hold till the morning!", "G4 G4 F4 A4 D5", "1 .5 .5 2 5")]


def words():
    """Every sung line: first beat, how, text, and (beat, beats, midi) for each syllable."""
    out = []
    for section, lines in (
        ("Verse", VERSE_WORDS), ("Fires", FIRES_WORDS), ("Chorus", CHORUS_WORDS),
        ("Lights", BREAK_WORDS), ("Last chorus", CHORUS_WORDS), ("End", END_WORDS),
    ):
        for bar, how, text, tune, lengths in lines:
            at = START[section] + bar
            lift = LIFT if at >= LIFT_BAR else 0
            beat = at * 4.0
            line = []
            names, spans = tune.split(), lengths.split()
            assert len(names) == len(spans), text
            for name, span in zip(names, spans):
                line.append((beat, float(span), midi(name) + lift))
                beat += float(span)
            out.append((at * 4.0, how, text, line))
    return out
