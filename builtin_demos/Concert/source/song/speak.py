# Speaks every line that `make.py` needs, by one process that loads the model once. What is there already is skipped, so a
# second one started with `back` helps from the other end of the list.
import sys
import time

import torch

import cast
import voice

torch.set_num_threads(4)
begun = time.time()
todo = sorted(set(cast.lines()), key=lambda item: item[1])
for text, who, speed in reversed(todo) if "back" in sys.argv else todo:
    try:
        voice._speak(text, who, speed)
    except Exception as error:  # A voice that cannot say a line is told and left out by the choir.
        print("missing", who, text, error, flush=True)
print("spoken in", round(time.time() - begun), "s", file=sys.stderr)
