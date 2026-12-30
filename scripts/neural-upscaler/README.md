# The network of the upscaler `neural`

What trained the numbers in `neural-first.comp`, `neural-middle.comp`, `neural-last.glsl` and `neural-size.glsl`. The
engine needs nothing from here. Linux only, with an NVIDIA card for the training. The frames go to
`~/.cache/neural-upscaler`, or to `NEURAL_UPSCALER_DATA`, and take about 30 GB.

```sh
cd scripts/neural-upscaler
uv run capture.py --client ../../.cache/build/dev/client/client   # an hour: every demo of demos.py
uv run train.py NAME                                              # half an hour, judged on the demos in CHOOSE
uv run judge.py NAME                                              # once, at the end: the demos in TEST
uv run shaders.py NAME                                            # writes the shaders
uv run passes.py NAME                                             # shaders against network, and their time
```

- **What is learnt from.** `capture.py` runs a demo twice in step: at 640x360 with `temporal`, and four times the
  target's size in each direction, averaged down, which is the picture to reach. `hook.cpp` stands between the client
  and its SDL and writes what the `upscale` node read. So the training data is the engine's own hints and not a copy
  of the shader that makes them.
- **What is drawn beside them.** `drawings.py` makes fences, bars and discs whose true picture is known to any
  fineness. Demos have few wires thinner than a pixel, and a network that saw only demos let them fade away.
- **What is not learnt from.** `demos.py` names the split. The demos in `CHOOSE` pick between networks. The ones in
  `TEST` are looked at once, for the numbers that say whether a network ships.
- **What a network has to reach** on `TEST`: a tenth less error than `temporal`, still and moving, and no more flicker.
  Flicker is how much the error changes from one frame to the next.
- `upscale.py` holds what the shaders around the network do, in PyTorch. Change them together, and hold them together
  with `passes.py`.
