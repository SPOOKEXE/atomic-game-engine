# Concert

A band on a stage plays its own song to 5,200 people, with moving lights and a great deal of fire. It
is a film with cuts that begins again when the song ends. The song, the band and its sign were made
for this demo.

Run it: `just run --script builtin_demos/Concert/Concert.luau`, or pick `Concert` in the list of demos.

| Key | Does |
| --- | --- |
| Left, Right | goes to the part of the song before or after |
| Space | holds the show |
| C | next camera: the film, the crowd, the mixing desk, the stage, your own |
| W A S D, Q E, right mouse | move and look with your own camera |

## Everything follows a song sheet

`libraries/ConcertSongs` has a module beside each sound: its tempo, its parts (verse, chorus, solo and
so on), each stroke of the drums, the words with their times, and how loud it is. Lights, fire, band,
crowd and cameras read that sheet and nothing else.

| Kind of part | What the show does with it |
| --- | --- |
| `Intro` | dark, red light from behind, slow searchlights; the crowd claps in the last beats |
| `Riff` | a blast on the first beat, flames that run along the stage, a jumping crowd |
| `Verse` | light on the singer, rain on the wall, flames only where a line ends |
| `Build` | beacons on the wall, then spark fountains that grow bar by bar |
| `Chorus` | all lamps, flames and fire balls, the choir's arms up |
| `Solo` | the spot and a star of beams on one guitar and then the other, a curtain of sparks |
| `Break` | lamps low, lights held up in the crowd |
| `Finale` | a chorus with rockets, paper and smoke too |
| `Outro` | the last strokes with rockets, and then the lights of the crowd in the dark |

## Your own song

1. Put the file in `assets/audio`, such as `assets/audio/my-song.mp3`.
2. Let the tool listen to it. It finds the tempo, the drums, the loudness and the parts:

   ```sh
   cd builtin_demos/Concert/source/song
   uv run --no-project --with numpy --with scipy python sheet.py ../../assets/audio/my-song.mp3 \
     ../../libraries/ConcertSongs/MySong.luau "My song" "My band"
   ```

3. Start the demo with the attribute `Song` set to `MySong`:
   `just run --script builtin_demos/Concert/Concert.luau --flag demo.attributes=Song=MySong`.

The tool guesses the parts from the sound, and it does not hear words, so the singer only sings when
the sheet has them. The sheet is a text file: change the kind or the first bar of a part by hand,
and the show changes with it. To choose the fire yourself, give the sheet a list `Cues`, and
`Auto = false` when nothing else shall burn. `libraries/ConcertShow/Cues.luau` says what a cue holds.

`source/song/score.py` has the notes and the words of our own song. `make.py` turns them into sound.

## Attributes

| Attribute | What it does |
| --- | --- |
| `Song` | the name of a song sheet |
| `Section` | the number of the part to start with |
| `Clock` | stands still at this second |
| `Eye` | a camera of your own, `x y z x y z`: where it stands and what it looks at, then a field of view |
| `Only` | the parts of the concert to make, such as `Stage Band` |
| `People` | how many people come |

## Where things are

| Folder in `libraries` | What it holds |
| --- | --- |
| `ConcertShow` | the clock, the sheet, the list of fire, where the band walks, the cameras |
| `ConcertStage` | the stage, the wall of pictures, the tank that carries the drums |
| `ConcertLights` | the lamps and their beams |
| `ConcertPyro` | flames, cannons, sparks, rockets, smoke and paper |
| `ConcertSound` | the sound of the fire, where it burns |
| `ConcertBand` | five musicians and a choir, their instruments and their moves |
| `ConcertCrowd` | the people before the stage |
| `ConcertKit` | makes meshes and looks for all of them |

## Where the assets come from

| Files | Made by | Licence |
| --- | --- | --- |
| `assets/audio/hold-till-morning.mp3` | `source/song`: the band is computed, the voices are spoken by Kokoro-82M and then put on the notes | MIT; the voice model is Apache-2.0 and is not in the repository |
| `assets/audio/*.wav` | `source/sound/effects.py`, computed, nothing recorded | MIT |
| `assets/image/fire` | `source/fire/fire.py`, computed | MIT |
| `assets/mesh/people`, `assets/image/people` | `source/people/people.py`, from the bodies, clothes, hair and skins of MakeHuman and MPFB | see below |

The people come from these packs, each published as CC0:

- [MPFB](https://static.makehumancommunity.org/mpfb.html) 2.0.18: the base body, its shapes and its rig.
  Its code is under GPL and none of it is here.
- [MakeHuman system assets](https://static.makehumancommunity.org/assets/assetpacks/makehuman_system_assets.html):
  skins, eyes, teeth, hair and shirts, released as CC0 in September 2020.
- `hair01`, `shirts01`, `pants01`, `shoes01`, `suits02` and `faceunits01` of the
  [asset packs](https://static.makehumancommunity.org/assets/assetpacks.html). Some `.obj` files in them still carry the line
  "license AGPL3" that the export tool of MakeHuman writes by itself. The lists inside the packs name CC0 for each
  piece used here.

To make the people again, unpack the addon and the packs side by side as `source/people/human.py` says,
and set `CONCERT_KIT` to that folder.
