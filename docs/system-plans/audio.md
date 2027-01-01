# Audio plan

**Status: proposed, nothing here is built.** Part 1, sound fields, is for v0.29. Part 2, the mixer and the audio
workbench, is for v0.30 (effects, zones and streams also stand under v0.29 as U02 and U03), but its slice A0 mends
faults of today and can go at once. Checked against `5c03d76bb` on 2027-01-02.

What the engine has is in the [audio and video skill](../../skills/atomic-audio-video/SKILL.md),
[audio](../../mono.engine/audio/AGENTS.md) and `mono.engine/scene/include/engine/scene/Sounds.hpp`: one stereo mixer,
five kinds of node, WAV and MP3, `Sound`, `SoundGroup` and `SoundService` with all signals, playback that late joiners
are in step with, and a listener that faces as the camera does.

**Ids.** S1 to S9, D1 to D5, K, U and P are those of sound fields. Slices of part 2 are A0 to A7, and A1 to A7 carry the
number of the phase they were in the older audio plan. Findings there are B, decisions E.

| what both parts touch | owner |
|---|---|
| shapes of many points, ramps inside `Takes` (new) | part 1 |
| `EmitterSize` of one `Sound`, ramps of every other node, filters, sends, zones, voices past the 128 takes | part 2 |
| ducking, variation and "why is it silent" as a Luau library | RS11 of [raysynapse](raysynapse.md), over values that exist. What needs a node comes here |
| the player's master volume | [escape menu](escape-menu.md) |
| choice of output device, and a felt channel for vests | H5 of [body haptics](vr-and-devices.md#body-haptics). Losing a device and getting it back is A5 |

## Part 1: sound fields

Checked against `ab0c3e5ad` on 2026-12-31, and its places in the code again on 2027-01-02. V1 to V10 are the rules of
[the video plans](video-features.md). Tags: `[C]` read in our code (all of Known), `[M]` measured by a probe, `[U]` asked for,
`[W]` from the web, `[G]` a guess.

### Goal

A forest, a river, rain or a crowd sounds from all of its places at once and swells as you move, for the same few voices
whether it has a thousand points or a million `[U]`.

| budget (targets, `release`, machine of V2) | 1,000 rows | 100,000 | 1,000,000 | probe today `[M]` |
|---|---|---|---|---|
| one pass, 20 a second, client thread | 0.02 ms | 0.1 ms | 0.15 ms | 0.003, 0.06, 0.09 ms |
| memory of the rows | 0.1 MB | 2.5 MB | 25 MB | 20 bytes a row, plus headers |
| device callback, all 128 takes | 0.2 ms of a 10.67 ms block | same | same | 0.08 to 0.12 ms, 0.41 under full load |

10,000 strikes in one tick: 0.3 ms, probe 0.11. The probe was a scratch program (`-O3`, 500 trees a hectare, 160 m of earshot)
on a busy machine; nine full tiles beside the ear took 0.14 ms.

**Past a limit:** a tile keeps 4,096 rows and joins more with their neighbours, which keeps the loudness. A world refuses rows
over 1,000,000. Both are counted and logged once.

Reference: [Point Cloud Sound](https://blog.runevision.com/2026/06/point-cloud-sound-for-irregular-shaped.html), the system in
the video `[W]`: one loop for all points, loudness the sum of area over distance, direction and spread from the mean unit vector.

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does a world with plants and water sound by itself? | no, only with a `SoundField` (new) in it. Studio inserts ready ones for leaves, water and rain | old games rustle after an update |
| D2 | who judges the sound? The README of our clips says nobody has listened to them | you, by WAV files. A script bed goes only after your yes | numbers alone |
| D3 | may the three `WildSound` demos sound different? A `Sound` fades with the square of distance, a field with distance, as air does | yes, far woods and falls carry further | fields copy the old curve |
| D4 | do points that a server script writes reach the clients? | no, it raises | up to 25 MB for each player who joins |
| D5 | are points that a script or plugin wrote saved with the game? | no, their source writes them again | a new kind of data in the game file |

Assumed: under a roof all fields drop to a quarter, as `WildSound` does, until U02 brings filters.

### Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | mixer | `mono.engine/audio/src/Mixer.cpp`, `mono.engine/audiocodec/include/engine/audio/Sample.hpp:56` | 48 kHz stereo, 512 frames a block, one listener | K2 |
| K2 | nodes | `mono.engine/audio/include/engine/audio/Graph.hpp:58`, limit 1,024 at `:231` | five kinds. A placed voice takes three, so 341 fit | one more kind, `Takes` (new) |
| K3 | gain | `mono.engine/audio/src/Mixer.cpp:142`, `:377` | set at once, no ramp | ramps in `Takes` |
| K4 | commands | `mono.engine/audio/include/engine/audio/Commands.hpp:180` | ring of 1,024, 120 bytes each `[M]`, one producer, refuses when full | one kind |
| K5 | a voice now | probe, `release` library | 24 placed voices 0.10 ms a block, 96 take 0.45 `[M]` | |
| K6 | roll-off, pan | `mono.engine/audio/src/Spatial.cpp:40`, `:18` | square of distance; one ear alone at the side | |
| K7 | the seam | `client::SoundStage`, `mono.client/include/client/Sounds.hpp:270`, called at `mono.client/src/Client.cpp:1692` | rows to commands on the client's thread, a stage for each world | one field stage after the loop |
| K8 | plants | `LayerStream::PublishPlaced`, `mono.engine/vegetation/src/LayerStream.cpp:1601` | chunks of 16 m on the owner's thread; `CrownRadius`, `LeavesInSeason` | also writes rows |
| K9 | gusts one sees | `mono.engine/resources/shaders/wind-sway.glsl:7` | gusts that travel, on the card only | a twin in C++, one phase |
| K10 | rivers | `mono.engine/water/include/engine/water/RiverChannels.hpp:143` | sections with speed, depth, `Rapids`; falls with `Watts` | read |
| K11 | surf | `ShoreMap`; `SpraySource` in `mono.engine/water/include/engine/water/Spray.hpp:65` | the shore; each wave that hits rock, 32 sources | read |
| K12 | weather | `QueryWeather`, `FeltWind`, `RainExposureAt` | wind and rain at a place, a ray for a roof | read |
| K13 | `WildSound`, 1,898 lines | `builtin_demos/shared/libraries/WildSound/Senses.luau:45`, `:416`, `builtin_demos/shared/libraries/WildSound/Voices.luau:10` | a look round takes 15 turns of 0.09 s, the nearest place of each kind sounds, 24 sounds at most | half goes |
| K14 | storm sounds | `builtin_demos/shared/libraries/StormKit/StormView/Sounds.luau` | five loops without a place, levels set each frame | moves onto fields |
| K15 | hook families | `mono.engine/core/include/engine/core/Hooks.hpp:32` | five, none for sound; a mask of 8 bits | the family `sound`, by the mask rule of the video plans |

**From part 2. Nothing of it has to exist first.**

| its slice | here |
|---|---|
| Source shapes, A3 | **taken over** for shapes of many points. `EmitterSize` stays for one `Sound` |
| Sample ramps, A2 | **taken over** inside `Takes`. `SetGain` keeps its step until then |
| Voice limits, A5 | the 128 takes are one fixed reservation |
| Filters, occlusion and zones, A2 and A3, U02 of the roadmap | leaned on: they fill the five numbers of `FieldOpenness` (new) and take the node as a send |

### Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | do tile sums sound like the points? | cost at a million | compare at 400 ears | over 1 dB: smaller tiles | worst 0.30 dB an ear `[M]` |
| U2 | how big are steps between passes? | pumping | fly through crowns at 6 and 60 m/s | over 3 dB: more passes | 0.24 and 1.25 dB `[M]` |
| U3 | do four copies of one loop sound like a wide wood? | the whole idea | the WAV of S1 on your headphones | no: two files a bed | open `[G]` |
| U4 | what does the script half cost now? | the gain to claim | `just bench demo.wildforest` with and without `WildSound.Start` | under 0.05 ms a frame: claim only the sound | open |
| U5 | how many woody plants has a chunk? | rows in a tile | `Trees` over `Chunks` of `VegetationStats` in `WildForest` | over 1,000: join shrubs | open |
| U6 | do seas have a shore line to read? | no map, no surf | search demo scripts for oceans and `ShoreWaves` | few: S4 finds the line in terrain heights too | 12 name an ocean, 4 switch it on `[M]`: S4 does |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | `vegetation` | `SoundPoints` (new) in `scene` | a row for each tree and shrub, one for 8 m of grass | layer's stream | on publish, on felling | silent |
| join | `water` | `SoundPoints` | rows of rivers, falls and shores in earshot | `water` | when the channel or map object is another | silent |
| join | [foliage look](foliage.md) | strikes | rows of its ring `FoliageContacts` (new), past a cursor, turned into strikes here | that plan | once a frame | counted as lost; without it `Feet.luau` keeps its brushes |
| join | [placement graph](procedural-generation.md#part-b-placement-graph) | `SoundPoints` | its output `sounds` | the graph | on publish | silent |
| join | client | plants and field | one gust phase, and the 16 local gusts of W2 | client | each frame | gusts heard and seen apart |
| join | field | `WildSound` | nearest water, for gulls | field | when asked | nil |
| link | run of rows | its writer | a key by name | writer | on rewrite | replaced whole |

Not touched: physics (a script writes strikes from contacts), voice, video, and wormholes, which wait for A3.

### Model

**Rule:** power is added and its root is played, so one point cut in two, or a thousand summed into one, sounds the same.

```text
plants, water, rain, scripts, graph        contacts, waves, scripts
        | rows, when they change                   | strikes, in batches
  tiles of 32 m: runs of rows + one sum      8 m cells by kind, loudest 8
        |  pass, 20 a second                       |
  each layer x 4 sides: power, direction         grains
        |  step "Beds", gains ramped over 60 ms    |
     64 looped takes --------- Takes ------- 32 grain takes -> output
```

- **A row** is place, radius and strength: the square metres that sound, times a factor. Its run names a
  `SoundFieldProfile` (new), found by name as a `FoliageSpecies` is. The shipped ones can be copied and changed (V7).
- **A profile** has up to four `SoundFieldLayer` (new) children: clip, driver (none, wind, rain, the row's strength), the range
  it fades in over, pitch, earshot. Leaves have breeze, storm and rain layers over the same rows.
- **A pass** reads single points in tiles nearer than 48 m, sums past 64 m, and both by share between (V9). For earshot over
  256 m it sums 8 by 8 tiles. Power is `strength * (1 / max(distance, radius)^2 - 1 / reach^2)`: no edge at the end.
- **Direction** lies across gravity. A point's power goes to east, west, north and south by the squares of its unit vector.
  What has no side, overhead or inside a crown, goes to all four alike. Each side plays the loop from another place in it and
  pans to its own mean direction, times 0.8, so no ear is left with nothing.
- **Wind** is asked once a tile with the gust that plants show, so a gust is heard to come through the wood.
  Once W2 of [foliage look](foliage.md) stands, the twin takes the same 16 local gusts, so a blast is heard too.
- **Beds** are the 16 loudest layers of the mixer, not of a world: a joined client sounds its own worlds and the replicated one
  into one mixer (K7). All worlds put candidates into one list a pass, for grains too, and one choice is made. A bed gives
  way only to one 3 dB louder, by ramps.
- **Strikes** are summed by kind and cell. The loudest eight become grains and take on the power of the rest. Clip and pitch
  follow from cell, tick and size (V8). A full bank gives way only to a grain 6 dB louder, after a 10 ms fade.
- **Plant contacts** become strikes once a frame: strength is `Leaf` x speed in m/s x the rows it stands for (no count if
  `Leaf` is already their sum), radius half of `Size`, profile by the species name in `FoliageContacts.Species`. `Gust`
  rows are skipped: wind layers sound them.

The article adds amplitudes. Leaves are not in step, so thirty equal trees are 15 dB over one, not 30
([sums of sources](https://sengpielaudio.com/calculator-spl.htm)) `[W]`. Our engine has no
spread, so four takes make the width.
Rivals: **a `Sound` a tree** ends at 341. **The nearest place** jumps in a bend. **One voice, many positions**, as in
[Wwise](https://www.audiokinetic.com/qa/1177/how-do-i-simulate-a-sound-that-is-not-a-point-sound-source) `[W]`, still walks each.

#### The API

```lua
local leaves = Instance.new("SoundField") -- in a client script
leaves.Source = Enum.SoundFieldSource.Foliage -- or Water, Rain, Script
leaves.Parent = workspace

local crowd = Instance.new("SoundField")
crowd.Source = Enum.SoundFieldSource.Script
crowd.Profile = "Crowd"
crowd.Parent = workspace
crowd:SetPoints("north stand", rows) -- buffer of x, y, z, radius, strength as float32
crowd:RemovePoints("north stand")
crowd:Strike(hits)                   -- the same five numbers, each heard once
local bank = crowd:FindNearest(feet) -- Vector3?

SoundService:AddFieldStep("Beds", function(beds: buffer, count: number, seconds: number)
	-- once a pass, 32 bytes a bed: write level, pitch or direction
end)
```

`Volume` and `Drive` (own wind or rain) go from 0 to 10. `SoundGroup` works as on a `Sound`. A step gets the chosen beds of its
own world. Steps share 0.2 ms a pass; one over it three times in a row is taken out with a warning. Sound is only shown, so a
time may cut it (V6). The pass runs in `client`, on no worker. Clips come from `SoundCatalogue`.

### Placement

| data | lives | who marks change | crosses | decides or only shown |
|---|---|---|---|---|
| field, profile | components | the property | replicated on change | shown |
| rows, sums | `SoundPoints`, a local resource of a client with a device | the writer, by key | 0 to the network, never saved | shown |
| levels | one `SoundFieldStage` (new) for the mixer, in `client` | the pass | at most 128 commands a pass, 15 KB; 0 when ear, drive and rows rest | shown |
| takes | a bank of 128, made with the mixer: 96 sound, 32 fade out where one gave way | the command | samples | shown |

| stage | thread | may wait for | grain |
|---|---|---|---|
| write rows | the world's owner | nothing; 4,096 rows a frame, and a run shows once it is whole | a run |
| pass, steps, commands | client, after `SoundStage` | nothing | a world, then one choice |
| mix takes | device callback | nothing: no lock, no allocation, no clip freed there | 512 frames |

Openness comes from five rays a pass, in turn over twelve level and eight
upward ways, so all are seen in 0.2 s. Where one meets a roof, rain gets a row.

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `client::SoundFieldStage::Sync` (new) | the pass | ms | first budget |
| `TakeMixMilliseconds` | `AudioMixer::Render`, exists | ms | callback |
| `sound.field.points`, `.sums`, `.beds`, `.grains`, `.commands` (new) | the pass | count | V1, V3 |
| `sound.field.joined`, `.refused`, `.stolen` (new) | writer, bank | count | limits |

Records: a family `sound` (new), off by default at one branch: `sound.field` (each bed: layer, side, power, direction) and
`sound.grain` (each grain: cell, strikes it stands for).

**Studio:** a `Sound Field` panel beside World Streaming lists beds with level bars, why a layer is silent, grains and counters. A
click plays one bed alone. The viewport shows points by kind and loudness, tiles, and an arrow for each side.

### Goes away

| old part | what | proof | in slice |
|---|---|---|---|
| wind, grass and rain in `Choose.Beds`; `gusts` | delete | the layer test has the same places | S3, S6 |
| `ring`, `gather`, `follow`, `waterAt`, `describe`, `water`, `surf` | delete, about 200 lines | no `GetWaterAt` in `Senses.luau` | S4 |
| `Senses.roof`; the five loops of K14 | replace: rays, fields, three script rows for roar and wreckage | no `RenderStepped` in K14 | S6 |
| `Birds`, `Feet`, `Play`, beds of insects and rooms; thunder | keep: single voices, or no place | their tests | |

### Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | `Takes` and the pass, fed by a test, rendered on `OpenNullDevice` | P1: a small point at the right is 16 dB louder there, within 0.5; four round the ear differ by under 0.1 dB. P2: with a constant clip no two neighbouring samples differ by over 1/1000 of the level at 60 m/s while points come and go. P3: sums and points agree within 0.5 dB at 400 ears. P4: 0 allocations in the callback. WAV | `just test`, `just bench suite.engine.audio.bench.mixing` | 0.2 ms a block, 128 takes | you say no at U3 twice |
| S2 | tiles, `SoundField`, profiles, script points, limits | P5: the budgets at three sizes. P6: a still world posts 0 commands and reads 0 rows; two worlds of 16 beds hold the loudest 16 in all. P7: rows written in any order give the same beds, bit for bit. P8: a server holds 0 rows and `SetPoints` raises. P9: row 1,000,001 is refused, counted, logged once | `just bench suite.client.bench.sound-field` (new id), `just test-pr` | 0.15 ms a pass | twice the budget after one round |
| S3 | plants, wind by tile, the gust twin | P10: C++ and shader gusts agree within 0.001 at 1,000 places. P11: felling a tree rewrites one run. P12: `WildForest` has 0 script wind beds. WAV | `just test-pr`, `just bench demo.wildforest` | 0.3 ms in a frame with new chunks | you say no |
| S4 | rivers, falls, shores | P13: 1 m across the middle of a river's bend changes no ear by over 0.5 dB. P14: the two levels point to a fall 50 m off within 10 degrees. P15: 0 asks for water from bed code in `SurvivalIsles`. WAV | `just test-pr`, `just bench demo.survivalisles` | 0.05 ms a pass | you say no |
| S5 | strikes, grains, waves on rock, plant contacts | P16: 10,000 strikes in a tick start at most 8 grains with the summed power within 0.1 dB. P17: 60 m/s through 100 crowns never holds over 32 | `just bench suite.client.bench.sound-field` | 0.3 ms a batch | contacts are late: ship without |
| S6 | rain, roofs, openness, K14 | P18: in a closed house leaves are 12 dB lower, within 1, after 1 s and with no step over 1 dB a pass. P19: rain on its roof differs by under 1 dB between ears | `just test-pr`, `just bench demo.weather` | 5 rays a pass | rays over 0.05 ms |
| S7 | steps, records, Studio panel | P20: a step that halves levels makes 6 dB; one of 5 ms is out after 3 passes. P21: with no reader 0 records. P22: each bed in the panel names its clip | `just hooks-check`, `just test-pr` | 0.2 ms of steps | none |
| S8 | docs page, skill row, both languages, browser | P23: all checks pass, `WildForest` has 0 script errors in the browser | `just docs-pages-check`, `just skills-check`, `just browser-check "WildForest"` | 0 ms | none |
| S9 | three rounds of optimisation | P24: every budget holds at p95 on a quiet machine | `just bench suite.client.bench.sound-field` | the budgets | a round gains under 5 % |

S1, S3 and S4: the numbers pass first, then the slice stays open until you have listened to its WAV.

The walk, in Studio Play on `WildForest`: insert leaves, turn under a tree, go to the creek, raise the wind, step into the cabin,
mute the bed in the panel, stop. Then with a second play client.

### Not doing

- Filters, echo, height by ear, headphone models, Doppler for beds. A2 and A3 hold them.
- Two ears (split screen): the client hands every world one listener. Reopen when the mixer takes two.
- Painted water, and trees past the layer's `ViewDistance`.
- A field that decides, such as animals that hear.

### Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| three nodes for each take | 0.45 against 0.10 ms at 96 `[M]` | and no ramps | nodes cost nothing |
| the pass on the card | 0.09 ms on the CPU `[M]` | the answer comes late | over 100,000 points in reach |

## Part 2: mixer, space, streams and workbench

Tags as in part 1. What is not marked comes from the older plan and was looked for in the code: no match.

### Faults of today

Seen while reading. None was run, so what is heard is deduced.

| # | where | what is wrong | why it matters |
|---|---|---|---|
| B1 | `mono.client/src/Sounds.cpp:711`, `:747` | the start of a `Sound` is posted for a tenth of a second ahead, without `RetainDeadline`. The mixer applies a command past the end of its block at that end (`mono.engine/audio/src/Mixer.cpp:475`) and lets `Play` wait only with that flag (`:111`) | each start falls on a block edge, up to 10.7 ms off, which [the module's rules](../../mono.engine/audio/AGENTS.md) forbid. Thunder and video set the flag. `Behind` (`Sounds.cpp:667`) counts a wait that did not happen. The test "nothing is mixed before the scheduled start" renders one block, so it passes |
| B2 | `mono.client/src/Sounds.cpp:282` | a voice is opened when the queue has room. Whether the graph has room is not asked. Past 1,024 nodes `Adopt` refuses on the device's thread, and the stage is not told | the sound is silent for as long as it plays, also when nodes come free, with no log and no count. Which sounds lose is the order of the rows, not loudness |
| B3 | `mono.client/src/Sounds.cpp:602` on | every playing `Sound` has a voice, also far past its `RollOffMaxDistance`, where the mixer still renders it and multiplies by zero | silent sounds fill the 341 places of B2 and cost as much as loud ones |
| B4 | `mono.engine/audio/src/Mixer.cpp:267`, `:345` | `Find` and `InputsOf` walk all ids for each node, in each piece of each block (`mono.engine/audio/src/Graph.cpp:83`) | the work grows with the square of the nodes. `ScratchFor` already has the order, so the index can stand beside it |
| B5 | `mono.client/src/Sounds.cpp:105` | `Add` over a name that is there drops the old samples at once. Only `Remove` keeps what a voice still plays. Studio adds again when an asset is made again (`mono.studio/src/Assets.cpp:529`) | the device's thread can be the one that frees them, which the module forbids |
| B6 | `mono.client/src/Client.cpp:1697` on | each world the client runs is heard from one and the same place, with or without a seam between them | music and sounds of a world one is not in are heard at the same numbers of metres. It may be wanted for worlds side by side: ask before A3 |
| B7 | `mono.engine/audio/src/Mixer.cpp:365`, `:377` | a placed sound is panned twice, by its fader and by its emitter | it is 3 dB quieter than one without a place. Mending it changes how loud every world is, so only with your yes |

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| E1 | the roadmap asks for a full audio workbench with nodes `[U]`. The older plan had a graph editor and a small timeline, and ruled out a full workbench, notation and composing | A6 as written: graph, clips, lanes, markers, tempo, export. Notation, recording from a microphone and foreign plugins stay out | a second plan for a music program |
| E2 | does a bus get a class of its own? | no, `SoundGroup` grows: it has a volume and nests already | two things that both mean "these sounds together" |
| E3 | the roadmap wants echo and traced sound, and says to ask you for references `[U]` | rays for openness and blocking (A3), no traced echo, until references are there | a tracer for sound is a plan of its own |

### Rules the work must keep

1. The device's thread allocates nothing, frees nothing, waits for nothing, logs nothing and runs no script. Delay lines
   and filter state are made on the owner's thread, handed over, and handed back to be freed.
2. A graph is checked and costed before it is live. The callback never finds out that one is too big.
3. Gameplay never waits for sound, its clock, a meter or a marker. Scripts get no sample clock.
4. Saved files and the network carry names and intent: no node ids, samples, meters, tails, or who won a voice.
5. What belongs to one client stays there: device, meters, solo, voice choice, how blocked a sound is.
6. `scene` knows no mixer and `audio` knows no store. Rays and portals are asked for in `client`.
7. Decoders believe the bytes they got, not the length a file claims. Every size is bounded before it is multiplied.
8. Live, tried out in Studio and written to a file go through the same code.
9. Nothing in a script's reach is a stub. A member appears with the node that honours it.

### What is missing

**Buses (A2).** On `SoundGroup`: mute, solo (Studio only), a limit of voices and a lean in priority, a chain of effects,
and sends before or after its fader. A return is an ordinary bus, so one reverb serves many sounds. A circle is refused
when it is made. A missing bus goes to the world's master with one warning. Each world has its own master under the
client's, so two worlds never write one number.

**Snapshots (A2).** A named set of sparse overrides (gains, mutes, sends, effect numbers), put in place as one change
with a ramp, and blended by weight. Names are looked up before, not on the device's thread. Uses: pause, under water,
near death, films, zones.

**Effects (A2).** Gain and pan; low and high pass; peak and shelf equaliser; compressor with a side chain, which is
ducking; limiter; delay and echo; reverb; distortion; meter; spectrum at a low rate. Each says its numbers with units
and bounds, its state in bytes, its delay in samples, what bypass does and its worst cost. Numbers that click are
ramped. Echo keeps its past inside the node: circles in the graph stay refused. Where branches meet, the shorter one is
delayed.

**One sound in space (A3).**

- `RollOffMode` (new): today's curve, inverse, linear, or a curve of the author baked into a small table. `RolloffScale`
  on the service.
- `EmitterSize` (new): a ball or a box. Inside it there is no hard direction.
- A direction with a curve: a speaker that is dull from behind.
- Doppler from the drawn motion of source and ear, times a scale of the world. A teleport, portal or respawn starts it
  anew, or the pitch sweeps. It multiplies with `PlaybackSpeed` once.
- Blocking: one ray at first, then a fixed pattern, a few in each frame, loud and near sounds first. Gives gain, a low
  pass and a send. An old answer fades back to open. Materials say what passes; a texture's name never does.
- Portals: the seams the picture already has give place, opening, length and a low pass, over a bounded number of hops.
  The strongest path wins, with slack. A sound heard through a door is not also heard straight through the wall. See B6.

**Zones (A3).** An `AudioZone` (new) takes its volume from its parent and holds a named environment, a priority,
distances to blend over, wet and dry, and maybe a snapshot. An environment holds size, decay, damping, diffusion and
early echoes. Impulse responses come later, cut into parts on a worker. Sound fields read the same zones through
`FieldOpenness`.

**Streams (A4).** Today every clip is decoded whole, up to 768 MB for one client
(`mono.client/include/client/Sounds.hpp:79`). Long music plays from a bounded ring that a worker fills. An empty ring
gives silence, one count and a ramp back in. A seek makes older work void. Files say in their metadata whether to
stream, with duration, loop points, cues, a seek table, and pieces that decode alone, so delivery fetches a window and
stops when the voice does.

- Ogg and FLAC are accepted as audio by name and cannot be decoded (`mono.engine/assets/src/ContentForm.cpp:78`). Each
  needs a licence on record, a pinned version, fuzzing and a ceiling for its output.
- Clips are brought to 48 kHz by straight lines between samples (`SampleBuffer::ConvertTo`), and another speed is played
  the same way. A band-limited filter belongs in the worker, and a cheap one with its state made beforehand in the
  voice.

**Voices (A5).** Limits for all, real, streamed, one-shot, per world and per bus. A score from the author's `Priority`
(new), the bus, loudness at the ear, blocking and whether it already sounds, with slack so that two do not swap each
frame. One that loses keeps its place in the clip without being mixed and comes back with a ramp. Interface and speech
may reserve places. A thing that is refused is counted with its reason.

**Device (A5).** `OpenDevice` runs once. Where it finds no output, the client is silent until it starts again. Not
checked: what SDL does by itself when the default output changes. Wanted: notice a loss, go on in silence, open again,
build the voices from the rows, fade in. When an app is put to sleep, music catches up or waits, and one-shots that ran
out are dropped: `PlaybackPolicy` (new) of the sound, which also holds for a clip that arrives late.

**Workbench (A6).** A graph as versioned plain data: names, closed kinds of nodes, typed wires (sound, control, event,
side chain), open numbers, other graphs inside, lanes, markers. Layout is kept apart. It is compiled on a worker into
one fixed plan with its cost, and swapped in between two blocks. The timeline has clips, loops, markers and lanes on
whole samples or on beats as fractions. Steps, lines and one bounded curve; a free curve is flattened to a tolerance. A
seek skips markers. A film sends events from its own clock ([cameras and films](camera-and-feel.md)). `angview` draws
it. The runtime knows nothing of the editor.

**Studio (A6).** A mixer panel: buses with level, mute, solo, meters, clipping, real and waiting voices, empty rings,
cost. Meters are read 20 to 30 times a second and only redrawn when seen. A waveform at several sizes, made at import,
with loop points and a button to listen. In the viewport: source, range, lobe, ear, zones, the chosen rays and doors.

**To a file (A6).** `OpenNullDevice` already renders without hardware, and the data factory copies its blocks. There is
no writer of sound files and no command. Wanted: a graph or a stretch of the timeline to WAV with rate, length, stems
and a cancel; a failed one leaves the old file.

**Scripts (A7).** Find a bus by name; put in or blend a snapshot over a time; start a published graph and set its open
numbers; `PlaybackLoudness`, peak and bands at a low rate; a signal with a reason when a clip cannot be had; in Luau and
JavaScript alike. The roll-off, Doppler and reverb members that `mono.engine/script/src/SoundService.cpp` lists as
absent come with their nodes.

Adaptive music, where the state of the game picks the layer (U03 of the roadmap), is snapshots, markers and streams
together. Nobody has designed it. Voice chat (also U03) has no plan: [session and social](session-and-social.md) leaves
it out.

### Slices

| id | what | done when | command |
|---|---|---|---|
| A0 | the faults B1 to B5; counts of refused voices and clipping where a person sees them, for `CommandQueue::Dropped` and `MixReport::Clipped` have no reader outside tests and the data factory | a start lands on its own sample, tested over 12 blocks. 400 sounds: the nearest are heard, the rest are counted. 0 frees in the callback while an asset is made again | `just test`, `just bench suite.engine.audio.bench.mixing` |
| A1 | state of effects handed over and back, several changes as one, pieces of a block that do not matter to the result | one block of 512 and uneven pieces give the same samples. 0 allocations and frees in the callback | the same |
| A2 | buses, sends, ramps on all nodes, effects, snapshots, meters | circles and too dear graphs are refused before they are live. No click in a change. Two worlds stay apart. Speech ducks combat | the same |
| A3 | curves, sizes, directions, Doppler, blocking, zones, portals | 0 rays from the callback, a fixed number a frame. A door that shuts is heard, and nothing is heard twice | `just test-pr` |
| A4 | streams, metadata, resampler, codecs | an hour of music in flat memory. A late network gives counts, not waits. An old seek is never heard | `just test-pr` |
| A5 | voice limits and choice, devices, sleep | a burst of sources stays in every limit. Pulling the plug does not stop the game, and sound comes back | `just test-pr` |
| A6 | graph, compiler, timeline, Studio, export | a document survives a round trip. A hostile one is refused. A hidden panel does no work. File and live agree within a stated tolerance | `just test-pr`, `just ui-check` |
| A7 | script surface in both languages, docs, skill | bindings, methods, saves and availability agree | `just docs-pages-check`, `just skills-check` |

A0 stands alone. A2 needs A1. Zones in A3 need A2, curves and Doppler do not. S6 of part 1 gets its filters when A2 and
A3 stand. A7 may go piece by piece with each slice. Measure with the count of voices, kinds of node and the 99th share
of block time beside the 10.67 ms of a block.

### Not doing

- Feedback in the graph, foreign audio plugins, script code inside the mixer, one graph machine for sound, picture and
  physics.
- Surround and headphone models. Reopen with devices and ears to test them.
- Several ears mixed into one output. Never the middle of two listeners: nobody stands there.
- Evening out loudness by itself. Studio may suggest a level. RS11 asks for the same rule.
- Mixed sound over the network.
- A mixer on `engine::graph`. `graphcore` orders the nodes; clock, deadlines and sums stay in `audio`.
