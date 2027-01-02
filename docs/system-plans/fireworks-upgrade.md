# Fireworks upgrade plan

**Status: proposed, nothing here is built.** Branch: new, on top of a demo that works. For v0.29. Checked against
`cfff5d944` on 2027-01-02.

What the demo does today is in its [README](../../builtin_demos/Fireworks/README.md), and what its effects are made of in
[the effects guide](../engine/EFFECTS.md#sparks-and-stars). The ideas come from [PyroViz](https://app.pyroviz.com/), a
fireworks show designer in the browser. Every panel, tab and dialog of it was opened on 2027-01-02 `[W]`.

Tags: `[C]` read in our code, `[M]` measured, `[U]` asked for, `[W]` seen on PyroViz, `[G]` a guess with a probe.

## Goal

The Fireworks demo becomes a show designer with the reach of PyroViz `[U]`, in a real 3D world with friends in it: 110
fireworks in place of 44, sky writing, venues and weather, patterns, own fireworks, live pads, and a still picture at any
second that is the real one.

Every limit is a **target**. No release numbers exist, so N1 measures first and may move them, in writing.

| budget | limit | scene | today |
|---|---|---|---|
| frame, no editor | 8.3 ms, slowest 1 % under 16.6 | finale of `Midnight Parade`, 2560 by 1440, RTX 4090, `release` | 26.6 ms `[M]` |
| what the editor adds | 3 ms playing, 2 ms paused | the same, all panels open | 28 ms playing `[M]` |
| jump to any second | 250 ms to the real picture, 33 ms to the drawn one | the finale, 98 shells in the air `[M]` | drawn lines only |
| show as text | 60,000 bytes, as now | 1,500 cues, 200 groups, 64 own fireworks | 26,484 bytes at 1,011 cues `[M]` |
| load | no more than 20 % over today | 110 fireworks in place of 44 | N1 measures |

Today's times are from a `dev` build on a busy machine, 2026-12-30. They are far too high for `release`; do not compare.

**Real uses.** One person writes a three minute show to their own song. Four friends play pads at once and keep the take.
A developer copies one shell, or the pattern tool, into another game.

**What we take `[W]`:** the breadth of its library (291 effects in 13 families), its 15 patterns with a dashed preview,
variants of a firework, seeds, pads with recording, venues with conditions, cameras, checks. **What we leave:** see Not
doing. Where we are ahead already: several people edit one show, one walks through it, and light falls on a real ground.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | How high do shells go? Ours climb 42 to 84 m, real ones and PyroViz 95 to 254 m | real heights in new shows and venues, old shows stay as they are, one setting for it | all shows stay small: a stadium and a harbour look like toys |
| D2 | How many venues? PyroViz has 7 | four: today's field, mountain lake, harbour city, stadium | each more is about one more slice of N3 |
| D3 | How many fireworks? | 110, at least one of each family of PyroViz. Theirs are often one shell in many colours, ours can be recoloured | 290 rows, most of them colours |
| D4 | MIDI pads in v0.29? | no. Keys and mouse now, MIDI as a later row over the [device bridge](../engine/VIRTUAL_DEVICES.md) | N8 grows by a device script and needs someone with a pad |
| D5 | May the rack models, the six first shells and three sounds of FireHazardLabV2 ship? | you ask their author. N4 makes own sounds in any case | N4 also makes own racks in Blender |
| D6 | Who judges the sound? Nobody has listened to the demo yet | you, once, at the end of N9 | it stays unheard, and the README says so |

Assumed, say if wrong: a show is still shared by all on the server and kept by name. Old shows open and look the same. The
look of the editor stays. No text, name or picture is copied from PyroViz. Nothing of this needs an account or the web.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | the show | `builtin_demos/Fireworks/libraries/FireworkShow/Document.luau:147` | every edit is one checked step on a table that never changes; 1,500 cues, 48 racks | groups, seeds, notes, venue, own fireworks |
| K2 | its text | `builtin_demos/Fireworks/libraries/FireworkShow/Document.luau:372` | one line for each thing; an unknown first word is refused | new words, and more columns at the end of `cue` |
| K3 | undo, store | `builtin_demos/Fireworks/libraries/FireworkShow/Session.luau` | 200 steps, 60,000 bytes | versions, autosave |
| K4 | player | `builtin_demos/Fireworks/libraries/FireworkShow/Playback.luau:16` | server fires, 96 shells at once, then the oldest goes | seed, seek |
| K5 | paused picture | `builtin_demos/Fireworks/libraries/FireworkDesk/Ghosts.luau` | lines worked out from the numbers of a shell | only for what is not fired yet |
| K6 | fireworks as data | `builtin_demos/Fireworks/libraries/FireworkKit/Presets.luau`, `Assortment.luau`, `Shell.luau` | 44 works, no script while a shell flies | families, variants |
| K7 | heights | `builtin_demos/Fireworks/libraries/FireworkKit/Catalogue.luau:42` | 42 m for 3 inches to 84 m for 8 | D1 |
| K8 | racks | `builtin_demos/Fireworks/libraries/FireworkKit/Racks.luau:40` | the tube comes from a number modulo the tubes: none is ever used up | N10 |
| K9 | sequence tool | `builtin_demos/Fireworks/libraries/FireworkDesk/Inspector.luau` | shots, beats apart, lean, 4 ways over the racks. Once laid, it is loose cues | patterns and groups |
| K10 | library panel | `builtin_demos/Fireworks/libraries/FireworkDesk/Library.luau` | name, number, kind | search, filters, own |
| K11 | venue | `builtin_demos/Fireworks/libraries/FireworkKit/Field.luau` | one night field | N3 |
| K12 | music | `builtin_demos/Fireworks/libraries/FireworkShow/Tracks.luau`, `builtin_demos/Fireworks/source/music/band.py` | 2 tracks made in code, waveform | N9 |
| K13 | births | `SeedOf`, `mono.engine/effects/src/ParticleSystem.cpp:100` | chance is a pure function of emitter id, birth and purpose. Two copies of one shell never match, as their ids differ | a seed of the effect |
| K14 | start part way | `PlayEffect`, `mono.engine/effects/include/engine/effects/VisualEffects.hpp:305` | takes seconds, which scripts cannot give. Events over 0.25 s old are skipped (`CATCH_UP_SECONDS`, `mono.engine/effects/src/VisualEffects.cpp:46`), so a shell started late never bursts right | a real catch up |
| K15 | limits | `mono.engine/effects/include/engine/effects/VisualEffects.hpp:171` | 4,096 followed particles, 32 flashes, 32 sounds, 2,048 effects at particles | nothing: N12 watches the refusals |
| K16 | lamps | `MAX_SCENE_LIGHTS`, `mono.engine/render/include/engine/render/SceneLight.hpp:36` | 16 a view | [many lights](many-lights.md) |
| K17 | births in shapes | `ParticleShape`, `mono.engine/effects/include/engine/effects/Particles.hpp:87` | box, ball, cylinder, disc | points, for hearts and letters |
| K18 | wind | `FeltWind`, `mono.engine/scene/include/engine/scene/environment/GlobalWind.hpp:50` | wind of the world. Particles do not feel it | N2 |
| K19 | water | `docs/engine/RENDER_GRAPH.md:92` | water is drawn before see-through things, so bursts are probably not mirrored: deduced, U2 | N3 |
| K20 | demo parts to share | `builtin_demos/Concert` (`ConcertPyro`, `ConcertCrowd`), `builtin_demos/shared/libraries`, harbour of `builtin_demos/ViewModes` | flames, fireballs, a crowd of 5,200, weather, a town | moved to `shared` where two demos use them |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | What does it cost to run 98 shells forward to their age, up to 9 s each? | the whole idea of a true paused picture | N1: one shell, then 98, stepped at 1/60 and at 1/30 s, timed on both paths | over 250 ms: lines while dragging, real shells half a second after the hand rests | |
| U2 | Does a burst show in water? | lake and harbour stand on it | a scene of `Water` with one shell over it, looked at from the shore | no: bursts are drawn once more into the picture water mirrors, as falls are (`docs/engine/WATER.md:367`) | |
| U3 | How many bytes does an own firework need? | 64 of them, in 60,000 bytes with the show | write 5 variants as changes to their parent, count | over 250 bytes: 32 in place of 64 | |
| U4 | Does a letter of 60 stars read from 300 m? | sky writing is the best loved show kind | one `8` and one heart at 250 m height, 5 seeds, shown to a fresh reader | not read in 4 of 5: more stars, or words from drones only | |
| U5 | What do 110 works add to load and card memory? | each work keeps one built copy (K4) | N1: load with 44, then each work twice | over 20 %: build a work when a show first names it | |
| U6 | What does a finale do under the limit of three large flashes a second? | [game feel](camera-and-feel.md) F3 builds it for all games, and a finale is what it is made for | count large flashes in `Midnight Parade` by its rule | many: softer sky flash in shows, the limiter stays on | |

## Joins

| kind | from | to | what crosses | owner | when | if missing |
|---|---|---|---|---|---|---|
| join | cue | effect | seed, seconds | server | when lit, on a seek | no seed in the cue: its own id, as `turn` is now |
| join | wind, rain, haze | particles, sky, sound | `Workspace.GlobalWind`, rows of the venue | show document | on an edit | still and clear |
| join | [vfx](vfx.md) V2, V3 (v0.30) | N1 | the seed of `Play`, catch up | N1 builds both, V2 and V3 use them and lose those lines | | |
| join | [many lights](many-lights.md) M1, M4 | bursts | more than 16 lamps a view | that plan | | 16 nearest, as now |
| join | [look and light](look-and-light.md) L4, L10 | cameras, sky | exposure, focal length | that plan | | fixed exposure, field of view |
| join | [audio](audio.md) | N9 | filters, echo | that plan | | delay and level only |
| join | [game feel](camera-and-feel.md) F3 | flashes | the player's limit | that plan, applied last | each frame | no limiter: U6 alone |
| link | cue | group, own firework | id | document | on an edit | a dead id is refused with its edit; removing an own firework that is used asks first |
| map | old text | new text | both read. Old words keep their meaning, missing columns are the old behaviour | `Document.FromText` | load, paste | an unknown word is refused with its line, as now |
| map | own firework | preset | parent and changed fields, each with a range | `Shell.Build` | when first used | a parent that is gone: refused on load, by name |

Not touched: physics, accounts, the browser client (it plays what the client plays), Studio.

## Model

**Rule:** the show is data, and every picture of it is a function of show, second and seed. What cannot be written as a row
of the show, or as numbers of a firework, is not built.

So a pattern, a pad take, a drone flight and a changed firework are all rows. Two people, a pause and a film see the same.

```
pattern, pad, pen, pasted text --op--> Document (rows) --> Playback --seed, seconds--> VisualEffect
                                         |  \--> checks, sheets, map (read only)
venue, wind, haze, heights --------------/   \--> cameras, film
```

**Requests to the engine**, each with a second user, as the demo cannot build them from parts:

| name | what | other users |
|---|---|---|
| `VisualEffect.Seed` (new) | whole number; 0 is today's chance by id | spells, replays, picture tests |
| `VisualEffect:Play` with seconds | starts part way and shows what a run to there would show, in a bounded number of steps | cutscenes, late joiners |
| `ParticleEmitter.WindAffectsDrag` (new) | drag pulls towards the wind and not towards rest. Roblox has the name | camp fires, snow |
| `ParticleEmitter.Shutter` (new) | 0 to 0.1 s: a star is as long as its way in that time | sparks, rain, tracers |
| `ParticleShape.Points` (new) | births at up to 1,024 given points, thrown outward by their distance | runes, things that dissolve |
| `Sound.TravelDelay` (new) | a placed sound starts late by distance over 343 m/s | thunder, far guns |

**Rivals.** *Solve every star in closed form*, as PyroViz and `Ghosts.luau` do: exact seeks, but a second particle system
for one demo, without trails, light or wind. *Record a run and play it back*: 188 s of finale are gigabytes. *Run scripts
for patterns while the show plays*: no undo, no cue list, and a late joiner sees another show.

| use | pays when | avoid | because |
|---|---|---|---|
| graphs of events (K6) | any break of a break | a script for each shell | 98 in the air |
| variants as changes to a parent | always | a full copy | bytes, and a mended parent mends them |
| one row of an instance group for a drone | over 50 drones | a part and lamp each | 16 lamps (K16) |

## Placement

| data | lives | who marks change | crosses | decides or shown |
|---|---|---|---|---|
| show | server, copy with each editor | `Document.Apply` | the changed rows, 0 bytes while it plays | decides |
| particles | card, or its CPU twin | the effect's start | one row a shell: seed and seconds | shown |
| catch up after a seek | client, in the particle step | the clock's attribute | nothing | shown |
| drones | client, from the cue and the second | the clock | one group, only while they fly | shown |
| checks, sheet, map | editor | the show's version | nothing | shown |

Hot paths: the step and drawing of particles, and the timeline. Catch up is spread over frames, at most 8 ms in each.

## Instruments

| counter | where | proves |
|---|---|---|
| `effects.catchup.steps` (new), span of the same name | the particle step | the seek budget |
| refused events, flashes, voices (`Refused` exists, K15) | effects | no show loses a break unseen |
| shells alive, shells cut by `MOST` | `Playback` | a show fits |
| script time of each panel | `debug.profilebegin` in `FireworkDesk` | the editor budget |

Off: one branch each. Printed by `just bench demo.fireworks`.

## Goes away

| old part | what | proof | slice |
|---|---|---|---|
| `Ghosts.luau` for shells already fired | replace by the real ones. The ring that shows where a selected cue opens stays | paused picture is the played one, P2 | N1 |
| "Sequence of this firework" with its 4 ways | replace by patterns | all 4 are patterns | N6 |
| `CLIMBS` as the only heights | keep for old shows | P5 | N3 |
| tube by modulo | replace by a tube that is used up | P19 | N10 |
| `VIEWS`, four fixed places | replace by cameras | keys 1 to 4 still work | N9 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| N1 | Release numbers. Seed and catch up in the engine, a seed column in the cue, real shells on pause and seek | P1: the same cue fired twice, and on two clients, is equal to the byte in births. P2: at 20 places in `Midnight Parade` the paused and the played picture differ by under 2 of 255 in the mean. P3: a seek holds its budget | `just test-pr`, `just bench demo.fireworks` | 250 ms a seek, 0 when playing | U1 over 1 s: keep lines for dragging, real shells after |
| N2 | Look: `Shutter`, wind for drag, smoke that bursts light from inside, one glow for a far burst | P4: gold streaks join up, 0 dotted tails at 300 m in 6 pictures. Smoke of 5 shells moves 15 m in 5 s at 3 m/s within 10 %. With both at 0 all pictures are equal to the byte | `just test-pr` | 0.4 ms on the card in the finale | over 1 ms |
| N3 | Venues and conditions, real heights (D1), water (U2), crowd | P5: old shows equal to the byte in cues and heights. P6: 4 venues, each change under 2 s, racks land on its launch line. P7: a burst over the lake shows in it at the right place | `just test`, `just demo-check` | 2 ms over the field on the card | a venue over 4 ms |
| N4 | 44 to 110 fireworks, families below, own sounds | P8: each has number, name, height, width, time, price and a picture. P9: a fresh reader names the family of 9 of 10 from a 3 s clip, with the list in hand | `just test` | load budget | two families look alike: one goes |
| N5 | Shapes, letters, words, drones | P10: `10` to `0` and `HAPPY NEW YEAR` are read right by a fresh reader in 4 of 5 seeds from 300 m. P11: 300 drones hold 4 pictures and never pass within 1 m of each other | `just test-pr` | 0.5 ms | U4 fails twice: words by drones only |
| N6 | Patterns, editable groups, saved sequences | P12: 15 patterns; what was dashed is what is laid, equal in all times and leans. P13: changing the count of a group is one undo step, and its cues changed by hand stay as they are | `just test` | 2 ms for 200 cues | groups need to hold groups: left out |
| N7 | Library search and filters, effect editor, own fireworks | P14: "long gold hanging" lists a willow among the first 5. P15: an own firework is made, fired, saved, loaded and deleted by mouse alone. Junk in any field is held to its range | `just test`, `just demo-check` | 1 ms with 174 cards | U3 |
| N8 | Live pads and takes | P16: 16 pads, two players at once, a take is one undo step. At full snap every burst is within 1 ms of its beat; at 0 the take is what was played within one tick | `just test` | one remote call a press | a press waits over 100 ms on a local server |
| N9 | Sound and cameras | P17: a burst 343 m away is heard 1.0 s after it is seen, within 20 ms. P18: tapping 8 beats at 120 finds 120 within 1. 5 cameras, and Follow keeps every burst of the finale in the picture | `just test` | 0.2 ms | D6 |
| N10 | Checks, sheets, site map, notes, versions | P19: 10 planted faults, 10 found, 0 in our own shows. P20: a version from before 50 edits comes back as one undo step | `just test` | 2 ms after an edit, 0 when still | over 1 in 10 warnings is false |
| N11 | Four new shows, a film recipe with sound | P21: each show plays to its end with 0 refused events and 0 cut shells. P22: one command makes an `.mp4` with sound, in step within one frame | `just fireworks-film SHOW` (new), `just demo-check` | 10 s of work a second of film at 1440p | sound cannot be recorded without a window: silent film, music laid in after |
| N12 | Three rounds of speed, then README, skill, API notes, and this plan shrinks to what is open | P23: the first table holds, each round has a number before and after | `just bench demo.fireworks`, `just test-pr` | the first table | a round gains under 3 % |

Order: N1 first. N2 to N5 need N1. N6 to N10 stand alone after N1 and all edit `Document.luau`, so they land one at a time.
N11 needs N3 to N6.

### N3. Venues and conditions

Actors: everyone sees one venue; who may edit changes it. Field, mountain lake (calm water, both shores), harbour city
(barges as launch places, lit windows), stadium (pitch, stands, crowd).

| setting | range | zero, junk |
|---|---|---|
| wind, gusts | 0 to 20 m/s, 0 to 100 %, any direction | still air; junk keeps the old value, as all fields of an op do |
| haze, low cloud | 0 to 100 % | clear |
| sky | clear night, late dusk, full moon, broken cloud, light rain, light snow | clear night |
| heights | as drawn, real | old shows: as drawn |

*Walk:* open `Midnight Parade`, choose the harbour, racks stand on barges. Wind to 8 m/s: smoke leaves to the right. Undo
twice: the field is back.

### N4 and N5. The families

| family | new | made from |
|---|---|---|
| flowers | two-tone by halves, belts and slices; ghost shells whose light runs across; falling petals; 16, 24 and 48 inch giants | colour by birth direction, late colour keys |
| hanging | horsetail, time rain, spider, silver and two-step kamuro | drag, `Shutter` |
| special stars | bees, go-getters, 8-way crossette, strobe, tourbillion, falling leaves, flares on parachutes | noise, `Flicker`, `Squash` |
| breaks of breaks | three and five breaks on the way down, serpents, shell of shells | events (K6) |
| noise | timed reports, whistles, daylight salute | own sounds |
| ground | comet and mine fronts; V, W, Z and fan cakes; roman candles; rockets; waterfall up to 40 m; wheels; gerbs; fire pictures on a frame | several tubes in one work |
| stage | flame jets, fireballs, flash pots, coloured smoke, strobe pots | `ConcertPyro` (K20) |
| water | half flowers that open on the surface, floating fountains | venue with water only, else a check warns |
| shapes | heart, star, smiley, diamond, butterfly, 10 digits, 26 letters as one work with a text | `ParticleShape.Points` |
| drones | rings, wings, spiral, own words; each may carry a comet or a gerb | instance group |

A giant carries its weight: 48 inches may be lit once in 8 s, and a check says so.

*Walk for a word:* take Letters, type `SAY YES`, see seven dashed places, put it at a beat. Zero letters is refused; what is
not A to Z, 0 to 9, `!`, `?` or a heart is left out and the field says which. At most 24.

### N6. Patterns

Actors: an editor with one or more racks and fireworks chosen. Fan, sweep left and right, chase, outside in, inside out, V,
W, crossing, wave, slice, zigzag, X front, roll, scatter `[W]`, and "as the racks stand" for today's first way.

| setting | range |
|---|---|
| count | 1 to 200, and never past the cues left in the show |
| apart | 0 to 8 beats, or 0 to 10 s. 0 is all at once |
| lean | -75 to 75 degrees at each end, across, in depth or both |
| seed | for scatter: whole number, shown, with a button for another |

*Walk:* pick three racks and a comet, choose Wave, see dashed bars and dashed arcs in the sky, turn count to 24, press
Enter. Click one cue: its group lights up. Turn count to 12. Undo. Save it as "Blue wave", drag it to another beat.

### N7. Library and own fireworks

Filters: colour, family, calibre, height, time, loudness, role (opener, filler, accent, finale). Lists: all, favourites,
recent, mine. Search reads names, families and tags, no model. A card moves only under the pointer, one at a time.

Editor fields: colour, second colour and how they share the ball, colour it turns to, core, tail (none, short, glitter,
brocade, willow), end (none, crackle, strobe), stars 10 to 300, width 20 to 200 %, calibre 2.5 to 48 inches, running light.
Under "numbers": the fields of `Presets.luau`. It fires again on each change and says height, width and time.

### N8. Pads

16 pads on keys 1 to 4, Q to R, A to F, Z to V, which are free only while the Live panel is open. Each pad: firework, rack,
lean, "burst now" or "light now". Burst now fires a shell whose climb is hidden, and the take stores it as a cue lit early.
Snap 0 to 100 %. A take without a press adds nothing.

### N9. Sound and cameras

Settings of a show: music against fireworks 0 to 100 %, delay by distance 0 to 100 % (0 is none, for cutting to the beat),
tempo 40 to 240, beats in a bar 1 to 12, first beat, and a button to tap. Junk keeps the old value.

Audience (eye height, slight hand), wide, tripod, close, from the air; Frame, Follow, height 1 to 300 m, and up to 8 saved
views in the show. Cuts between cameras over time are C4 of [cameras and films](camera-and-feel.md), not ours.

### N10. What a check finds

A tube used twice, a shell too large for its tube, more than 96 shells at once, a cue lit before second 0, a burst after the
end, people inside the safety circle, a water work on land, a giant too soon, an unknown firework. The circle is a setting,
21 m an inch by default, which is the 70 feet an inch that PyroViz names for NFPA 1123 `[W]`. It is part of the game, and the panel says
that it is no advice for real fireworks. Sheets: cue list, racks and tubes, costs, each as text to copy by hand.

Notes sit at a second or on a cue, 200 letters each, 100 a show. A version has a name; one is kept by itself each 5 minutes
if something changed, the last 12 of those. Each is a stored show of its own, so the 60,000 bytes are not shared.

### N11. The shows

*Countdown* (harbour: digits, then words), *Still Water* (lake: waterfall, half flowers, slow willows), *Match Night*
(stadium: flames, mines and drones on a fast beat), *One Giant* (a 48 inch shell after a minute of small ones).

## Not doing

- **Scripts for real firing systems, load lists for real explosives, permits.** PyroViz has them. A wrong number there hurts
  people, and no one here can check one.
- Dealers' price lists, client review pages, casting to a TV, an editor in several languages.
- MIDI (D4), a song's beat found by itself in the game: `band.py` may find it offline, tap tempo does the rest.
- The sky lit by gas: smoke as a volume is S9 of [card simulation](card-simulation.md).
- Files from the player's disk: game scripts have no file dialog or clipboard. Text boxes do it, as now.

## Tried and rejected

| idea | why | reopen when |
|---|---|---|
| particles wound back (2026-12-30) | they cannot go back, so `Ghosts.luau` was made | N1 runs them forward again in its place |
| wind by a `VectorField3D` | it pushes all alike whatever their drag, and only the nearest counts | never for this |
| seeds as a new id for each effect | ids belong to the store | - |
