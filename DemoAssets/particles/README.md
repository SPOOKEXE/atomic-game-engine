# particles

The foxes of `Particles.luau`: `fox_backflip` holds 48 frames and `fox_jump` 59,
each on an 8 by 8 sheet at 24 frames a second. The cells after the last frame are
clear.

`source/foxsheet.py` cuts them out of the two clips beside it:

```sh
cd DemoAssets/particles/source
uv run --with pillow --with numpy --with scipy foxsheet.py .. fox_jump.gif fox_backflip.gif
```

The project's owner supplied both clips and says they may be given away. Who made
them is not recorded.
