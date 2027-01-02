# Who sings what: the voice, how large the body, how much ring, cents off, where in the stereo picture, how loud.
import score

LEAD = [
    dict(voice="am_fenrir", body=0.93, edge=8, detune=0.0, pan=0.0, gain=1.0, vibrato=0.3, late=0.0),
    dict(voice="am_onyx", body=0.97, edge=6, detune=-0.06, pan=-0.35, gain=0.34, vibrato=0.22, late=0.012),
    dict(voice="am_fenrir", body=0.9, edge=5, detune=0.07, pan=0.35, gain=0.34, vibrato=0.2, late=0.019),
]
# `part` is what a singer of the choir takes: the tune, a third over it, or an octave under or over.
CHOIR = [
    dict(voice="am_michael", body=0.94, part="tune", pan=-0.8, gain=0.5),
    dict(voice="bm_george", body=0.92, part="tune", pan=0.8, gain=0.5),
    dict(voice="am_onyx", body=0.88, part="low", pan=-0.55, gain=0.55),
    dict(voice="am_fenrir", body=0.86, part="low", pan=0.55, gain=0.55),
    dict(voice="af_heart", body=1.0, part="third", pan=-0.95, gain=0.38),
    dict(voice="af_bella", body=1.0, part="third", pan=0.95, gain=0.38),
    dict(voice="am_michael", body=1.02, part="third", pan=0.3, gain=0.36),
    dict(voice="af_heart", body=0.97, part="high", pan=0.6, gain=0.26),
]
GANG = [
    dict(voice="am_fenrir", body=0.95, pan=-0.7), dict(voice="am_onyx", body=0.9, pan=0.7),
    dict(voice="am_michael", body=1.0, pan=-0.3), dict(voice="bm_george", body=0.95, pan=0.3),
    dict(voice="af_bella", body=1.0, pan=0.0),
]


def lines():
    """Every (text, voice, speed) that is ever spoken."""
    for _, how, text, _ in score.words():
        if how in ("Lead", "All"):
            for singer in LEAD:
                yield text, singer["voice"], 0.85
        if how in ("All", "Crowd"):
            for singer in CHOIR:
                yield text, singer["voice"], 0.85
        if how in ("Gang", "Crowd"):
            for singer in GANG:
                yield text, singer["voice"], 1.0
    for singer in GANG:
        yield "Hey!", singer["voice"], 1.0
