# Sound fields plan

**Status: proposed.** Branch: new. Checked against `ab0c3e5ad` on 2026-12-31. V1 to V10 are the rules of
[the video plans](../video-features.md). Tags: `[C]` read in our code (all of Known), `[M]` measured by a probe, `[U]` asked for,
`[W]` from the web, `[G]` a guess.

## Goal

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

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does a world with plants and water sound by itself? | no, only with a `SoundField` (new) in it. Studio inserts ready ones for leaves, water and rain | old games rustle after an update |
| D2 | who judges the sound? The README of our clips says nobody has listened to them | you, by WAV files. A script bed goes only after your yes | numbers alone |
| D3 | may the three `WildSound` demos sound different? A `Sound` fades with the square of distance, a field with distance, as air does | yes, far woods and falls carry further | fields copy the old curve |
| D4 | do points that a server script writes reach the clients? | no, it raises | up to 25 MB for each player who joins |
| D5 | are points that a script or plugin wrote saved with the game? | no, their source writes them again | a new kind of data in the game file |

Assumed: under a roof all fields drop to a quarter, as `WildSound` does, until U02 brings filters.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | mixer | `mono.engine/audio/src/Mixer.cpp`, `mono.engine/audiocodec/include/engine/audio/Sample.hpp:56` | 48 kHz stereo, 512 frames a block, one listener | K2 |
| K2 | nodes | `mono.engine/audio/include/engine/audio/Graph.hpp:58`, limit 1,024 at `:231` | five kinds. A placed voice takes three, so 341 fit | one more kind, `Takes` (new) |
| K3 | gain | `mono.engine/audio/src/Mixer.cpp:142`, `:377` | set at once, no ramp | ramps in `Takes` |
| K4 | commands | `mono.engine/audio/include/engine/audio/Commands.hpp:180` | ring of 1,024, 120 bytes each `[M]`, one producer, refuses when full | one kind |
| K5 | a voice now | probe, `release` library | 24 placed voices 0.10 ms a block, 96 take 0.45 `[M]` | |
| K6 | roll-off, pan | `mono.engine/audio/src/Spatial.cpp:40`, `:18` | square of distance; one ear alone at the side | |
| K7 | the seam | `client::SoundStage`, `mono.client/include/client/Sounds.hpp:265`, called at `mono.client/src/Client.cpp:1682` | rows to commands on the client's thread, a stage for each world | one field stage after the loop |
| K8 | plants | `LayerStream::PublishPlaced`, `mono.engine/vegetation/src/LayerStream.cpp:1389` | chunks of 16 m on the owner's thread; `CrownRadius`, `LeavesInSeason` | also writes rows |
| K9 | gusts one sees | `mono.engine/resources/shaders/wind-sway.glsl:7` | gusts that travel, on the card only | a twin in C++, one phase |
| K10 | rivers | `mono.engine/water/include/engine/water/RiverChannels.hpp:143` | sections with speed, depth, `Rapids`; falls with `Watts` | read |
| K11 | surf | `ShoreMap`; `SpraySource` in `mono.engine/water/include/engine/water/Spray.hpp:65` | the shore; each wave that hits rock, 32 sources | read |
| K12 | weather | `QueryWeather`, `FeltWind`, `RainExposureAt` | wind and rain at a place, a ray for a roof | read |
| K13 | `WildSound`, 1,898 lines | `builtin_demos/shared/libraries/WildSound/Senses.luau:45`, `:416`, `builtin_demos/shared/libraries/WildSound/Voices.luau:10` | a look round takes 15 turns of 0.09 s, the nearest place of each kind sounds, 24 sounds at most | half goes |
| K14 | storm sounds | `builtin_demos/shared/libraries/StormKit/StormView/Sounds.luau` | five loops without a place, levels set each frame | moves onto fields |
| K15 | hook families | `mono.engine/core/include/engine/core/Hooks.hpp:32` | five, none for sound; a mask of 8 bits | the family `sound`, by the mask rule of the video plans |

**From [the audio plan](audio-system.md), v0.30, nothing has to exist first.**

| its section | here |
|---|---|
| Source shapes | **taken over** for shapes of many points. `EmitterSize` stays for one `Sound` |
| Sample ramps, Phase 2 | **taken over** inside `Takes`. `SetGain` keeps its step until then |
| Voice limits, Phase 5 | the 128 takes are one fixed reservation |
| Occlusion and zones, Phases 2 and 3, U02 | leaned on: they fill the five numbers of `FieldOpenness` (new) and take the node as a send |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | do tile sums sound like the points? | cost at a million | compare at 400 ears | over 1 dB: smaller tiles | worst 0.30 dB an ear `[M]` |
| U2 | how big are steps between passes? | pumping | fly through crowns at 6 and 60 m/s | over 3 dB: more passes | 0.24 and 1.25 dB `[M]` |
| U3 | do four copies of one loop sound like a wide wood? | the whole idea | the WAV of S1 on your headphones | no: two files a bed | open `[G]` |
| U4 | what does the script half cost now? | the gain to claim | `just bench demo.wildforest` with and without `WildSound.Start` | under 0.05 ms a frame: claim only the sound | open |
| U5 | how many woody plants has a chunk? | rows in a tile | `Trees` over `Chunks` of `VegetationStats` in `WildForest` | over 1,000: join shrubs | open |
| U6 | do seas have a shore line to read? | no map, no surf | search demo scripts for oceans and `ShoreWaves` | few: S4 finds the line in terrain heights too | 12 name an ocean, 4 switch it on `[M]`: S4 does |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | `vegetation` | `SoundPoints` (new) in `scene` | a row for each tree and shrub, one for 8 m of grass | layer's stream | on publish, on felling | silent |
| join | `water` | `SoundPoints` | rows of rivers, falls and shores in earshot | `water` | when the channel or map object is another | silent |
| join | [foliage look](foliage-look.md) | strikes | rows of its ring `FoliageContacts` (new), past a cursor, turned into strikes here | that plan | once a frame | counted as lost; without it `Feet.luau` keeps its brushes |
| join | [placement graph](placement-graph.md) | `SoundPoints` | its output `sounds` | the graph | on publish | silent |
| join | client | plants and field | one gust phase, and the 16 local gusts of W2 | client | each frame | gusts heard and seen apart |
| join | field | `WildSound` | nearest water, for gulls | field | when asked | nil |
| link | run of rows | its writer | a key by name | writer | on rewrite | replaced whole |

Not touched: physics (a script writes strikes from contacts), voice, video, and wormholes, which wait for the audio plan.

## Model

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
  Once W2 of [foliage look](foliage-look.md) stands, the twin takes the same 16 local gusts, so a blast is heard too.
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

### The API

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

## Placement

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

## Instruments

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

## Goes away

| old part | what | proof | in slice |
|---|---|---|---|
| wind, grass and rain in `Choose.Beds`; `gusts` | delete | the layer test has the same places | S3, S6 |
| `ring`, `gather`, `follow`, `waterAt`, `describe`, `water`, `surf` | delete, about 200 lines | no `GetWaterAt` in `Senses.luau` | S4 |
| `Senses.roof`; the five loops of K14 | replace: rays, fields, three script rows for roar and wreckage | no `RenderStepped` in K14 | S6 |
| `Birds`, `Feet`, `Play`, beds of insects and rooms; thunder | keep: single voices, or no place | their tests | |

## Slices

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

## Not doing

- Filters, echo, height by ear, headphone models, Doppler for beds. U02 and the audio plan hold them.
- Two ears (split screen): the client hands every world one listener. Reopen when the mixer takes two.
- Painted water, and trees past the layer's `ViewDistance`.
- A field that decides, such as animals that hear.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| three nodes for each take | 0.45 against 0.10 ms at 96 `[M]` | and no ramps | nodes cost nothing |
| the pass on the card | 0.09 ms on the CPU `[M]` | the answer comes late | over 100,000 points in reach |
