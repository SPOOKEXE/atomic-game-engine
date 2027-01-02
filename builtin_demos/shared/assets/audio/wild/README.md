# Wild sounds

What the forests and islands sound like. All of it is made from numbers by `builtin_demos/shared/source/audio/wild`:
no recordings and nothing downloaded, under the repository's MIT licence. The library `WildSound` plays them.

48 kHz, mono. Loops are 16 bit WAV without a seam. Brushes, wading and one-shots of a second or more are MP3 at 96 kbit/s, which
begin about a twentieth of a second late, so a sound that must meet a picture is WAV.

Every loop has a loudness of -26 LUFS over its whole length. Every one-shot has -18 LUFS in its loudest tenth of a second,
or less where its peak would pass -1.5 dB. How loud each is in the game is `WildSound/Clips.luau`.

## Make and check

```sh
cd builtin_demos/shared/source/audio/wild
uv run --with numpy --with scipy python make_sounds.py [name...]
uv run --with numpy --with scipy --with matplotlib python check_sounds.py [--table] [--pictures folder] [name...]
```

`make_sounds.py` needs `ffmpeg` with `libmp3lame`. `check_sounds.py` fails on clipping, a seam, a beep, or a sound outside
the band the real thing keeps. It cannot say whether a sound is a pleasure to hear: nobody has listened to these yet.

## The files

Band is where nine tenths of the energy lie. One-shots are numbered `name-1` to `name-takes`.

| Sound | Files | Seconds | LUFS | Peak dB | Band Hz |
|---|---|---|---|---|---|
| `wind-leaves` | 1 | 12.0 | -26 | -14 | 507 to 10852 |
| `wind-needles` | 1 | 11.0 | -26 | -12 | 268 to 3853 |
| `wind-grass` | 1 | 8.0 | -26 | -13 | 1745 to 12842 |
| `wind-ridge` | 1 | 11.0 | -26 | -10 | 74 to 976 |
| `surf-far` | 1 | 12.0 | -26 | -11 | 78 to 1081 |
| `surf-wash` | 1 | 9.0 | -26 | -13 | 332 to 4886 |
| `surf-pebbles` | 1 | 7.0 | -26 | -2 | 1363 to 6764 |
| `lake` | 1 | 9.0 | -26 | -5 | 215 to 1932 |
| `creek-small` | 1 | 7.0 | -26 | -8 | 595 to 2347 |
| `creek` | 1 | 7.0 | -26 | -9 | 300 to 1741 |
| `creek-big` | 1 | 7.0 | -26 | -12 | 184 to 1294 |
| `waterfall` | 1 | 6.0 | -26 | -13 | 70 to 3804 |
| `meadow` | 1 | 10.0 | -26 | -9 | 5272 to 13667 |
| `bees` | 1 | 6.0 | -26 | -11 | 220 to 1422 |
| `crickets` | 1 | 9.0 | -26 | -12 | 4259 to 4789 |
| `dawn` | 1 | 14.0 | -26 | -14 | 446 to 4901 |
| `campfire` | 1 | 8.0 | -26 | -3 | 66 to 787 |
| `cabin` | 1 | 7.0 | -26 | -9 | 46 to 336 |
| `chaffinch` | 4 | 2.4 to 3.0 | -18 | -15 | 2721 to 5502 |
| `tit` | 3 | 2.1 to 2.7 | -18 | -16 | 3578 to 5507 |
| `wren` | 3 | 3.8 to 4.6 | -18 | -13 to -12 | 4270 to 6884 |
| `blackbird` | 5 | 1.9 to 2.8 | -18 | -15 to -14 | 1509 to 2833 |
| `robin` | 4 | 1.8 to 3.2 | -18 | -15 to -14 | 2684 to 7596 |
| `cuckoo` | 2 | 3.9 to 5.3 | -18 | -13 to -11 | 512 to 666 |
| `woodpecker` | 3 | 1.4 to 1.6 | -18 | -5 to -3 | 518 to 2085 |
| `crow` | 3 | 1.7 to 2.2 | -19 to -18 | -8 to -7 | 856 to 2957 |
| `pigeon` | 2 | 5.3 | -18 | -12 | 400 to 506 |
| `gull` | 4 | 1.7 to 2.8 | -18 | -12 to -11 | 913 to 3831 |
| `owl` | 2 | 4.0 to 4.3 | -18 | -12 | 716 to 861 |
| `step-grass` | 5 | 0.2 | -22 to -18 | -4 to -2 | 48 to 12039 |
| `step-litter` | 5 | 0.2 to 0.3 | -20 to -18 | -2 | 64 to 16452 |
| `step-sand` | 5 | 0.2 to 0.3 | -18 | -6 to -3 | 42 to 5449 |
| `step-gravel` | 5 | 0.2 to 0.3 | -20 to -18 | -3 to -2 | 76 to 14435 |
| `step-rock` | 5 | 0.1 to 0.2 | -20 to -18 | -2 | 80 to 8800 |
| `step-boards` | 5 | 0.3 | -19 to -18 | -4 to -2 | 87 to 1934 |
| `step-water` | 5 | 0.5 | -18 | -8 to -7 | 284 to 10544 |
| `brush-grass-soft` | 4 | 0.5 to 0.6 | -18 | -10 to -8 | 2355 to 15288 |
| `brush-grass-hard` | 4 | 0.4 to 0.5 | -18 | -9 to -8 | 2268 to 15294 |
| `brush-fern-soft` | 4 | 0.5 to 0.6 | -18 | -11 to -9 | 1382 to 11839 |
| `brush-fern-hard` | 4 | 0.4 to 0.5 | -18 | -9 to -8 | 1342 to 11771 |
| `brush-bush-soft` | 4 | 0.6 | -18 | -10 to -7 | 944 to 10009 |
| `brush-bush-hard` | 4 | 0.4 | -18 | -9 to -8 | 991 to 10449 |
| `gust` | 3 | 3.9 to 4.0 | -18 | -9 | 394 to 8186 |
| `surf-breaker` | 4 | 4.8 to 4.9 | -18 | -8 to -6 | 73 to 4064 |
| `surf-hiss` | 3 | 2.6 | -18 | -10 to -9 | 1273 to 8854 |
| `land` | 3 | 0.3 | -18 | -6 to -5 | 44 to 491 |
| `wade` | 4 | 1.0 | -18 | -8 to -6 | 265 to 2779 |
| `twig` | 4 | 0.3 | -22 to -20 | -2 | 1075 to 6818 |
| `axe` | 4 | 0.7 | -18 | -3 to -2 | 151 to 1063 |
| `tree-creak` | 4 | 1.5 to 1.6 | -22 to -18 | -4 to -2 | 101 to 1358 |
| `tree-crash` | 2 | 5.1 | -18 | -6 | 38 to 6028 |
| `berries` | 4 | 0.4 | -18 | -3 to -2 | 675 to 8760 |
| `door` | 2 | 1.5 | -23 to -18 | -4 to -2 | 98 to 1903 |
| `sail` | 3 | 1.3 | -18 | -4 to -3 | 127 to 4886 |
| `rope` | 3 | 0.9 | -22 to -21 | -2 | 395 to 3373 |
| `foghorn` | 1 | 5.9 | -18 | -10 | 151 to 1055 |

## How they are made

| Kind | Made of |
|---|---|
| Leaves, needles, grass, ridge, gusts | Noise whose band and level follow a gust, for leaves and grass with a crowd of single touches |
| Surf | A far roar of several swells, the seething foam, breakers with a boom and a run, the backwash, knocking pebbles |
| Creeks, lake, waterfall | Bubbles that ring at the note of their size, over the rush of broken water. The more and the bigger, the larger the stream |
| Birds, owl, gull | Songs written syllable by syllable after the real ones (notes, rate, pitch range), with overtones, some breath and the echo of a wood |
| Crickets, grasshoppers, bees | Trains of strokes at the insect's own rate, and wing beats with overtones |
| Steps, brushes | A push into the ground for heel and sole, a rub, and the grains, leaves or drops that give way |
| Axe, twigs, trees, door, rope | Short blows and slips through the ringing modes of the wood |
| Foghorn | A reed horn of 150 Hz that ends in a grunt, and three echoes off the bay |
