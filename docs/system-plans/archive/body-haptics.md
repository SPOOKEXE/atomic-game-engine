# Body haptics plan

**Status: proposed.** Branch: new. Checked against `1f8eff07e` on 2026-12-30. Nothing here is built.

Tags: `[C]` read in our code, `[W]` read on the vendor's or Khronos's page, `[U]` asked for, `[G]` a guess
with a probe under Unknown. No haptic hardware was tried for this plan.

## Goal

A game says once where on the body something is felt and how. A pad, a VR controller, an electric suit and an
audio vest each play it as well as they can, on a desktop as in VR.

Real uses, from what a VR user told us about their suit and vest `[U]`. Music is ours:

| use | what is felt |
|---|---|
| a bullet goes in at the chest and out at the back | two short hits, front then back |
| rain | light taps that wander over the shoulders and the back for as long as it rains |
| lifting something heavy | arms and lower back tighten, and hold until it is put down |
| an explosion, an engine, music | low rumble over the whole trunk |

| budget | limit | where |
|---|---|---|
| mixing | 0.05 ms a tick with 16 effects | release client, one player |
| no effects | 0 bytes sent, 0 device calls after the stop | same |
| from the tick to the bytes leaving for a program | one frame | loopback, 60 frames a second |
| order rate to a program | at most 20 a second for each device, only on change | same |

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | how do we reach the OWO suit? | a small program beside the game, fed by the device bridge | linking their C++ SDK works on Windows only `[W]`, and we found no licence that lets us ship it |
| D2 | what becomes of `PlayRumble`? | it stays as the call for the motors of one pad, and shares the new mixer | removing it breaks scripts written for v0.28 |
| D3 | may we use the bHaptics SDK? | yes, in a small program kept apart from the engine's source | their agreement forbids putting the SDK under an open-source licence, and helping to build software like their Player or Designer `[W]`. Ask them before the engine ships its own effect editor |

Settled by you: every popular suit and vest is supported, and the person switches them on in the engine before a
game can use them. The switches, limits and script queries are the [device permissions plan](device-permissions.md).

Assumed, say if wrong: effects are local to one client and never decide anything; a server asks for one by a
remote, as it does for rumble; nothing is saved but the person's strengths and choices.

## The devices

| device | how it is driven | what it can do | what it cannot |
|---|---|---|---|
| OWO suit | their SDK over the local network, UDP port 54020, to the MyOWO app, which drives the suit `[W]` | 10 muscles: chest, stomach, arm, upper back, lower back, each left and right, 0 to 100 % each. A sensation has frequency 1 to 100 Hz, 0.1 to 20 s, strength, ramp up and down `[W]` | one sensation at a time. A new one ends the old one, and a lower priority is ignored `[W]` |
| Woojer Vest | sound. It is an ordinary audio output on Windows, macOS and Linux, by USB-C, 3.5 mm or Bluetooth `[W]` | six transducers, 1 to 250 Hz `[W]` | no SDK found. A reviewer says it tells left from right only `[W]`. Bluetooth adds delay `[W]` |
| bHaptics TactSuit, sleeves, gloves, visor, feet | their SDK to the bHaptics Player on the PC, Windows or macOS `[W]` | each motor by itself from 0 to 100: 32 in a TactSuit Pro, 40 in an X40, 16 in an Air `[W]` | no Player for Linux found |
| TrueGear | SDKs for Unity, Unreal and Android `[W]` | 40 motors and 2 electric points `[W]` | how a PC game reaches it was not found. They advise at least 100 ms between orders `[W]` |
| Razer Sensa HD | their C++ SDK through Razer Synapse 4 `[W]` | effects by name, whose files Razer hands out with its own app `[W]` | so a game cannot make an effect up while it runs |
| VR controllers and Vive trackers | OpenXR `…/output/haptic` `[W]` | strength 0 to 1, frequency and duration, which the runtime may clamp `[W]` | OpenXR 1.1.67 names no vest or suit: a text search of the specification finds none |
| pads | SDL, built `[C]` | a heavy and a light motor, sometimes two triggers | places on the body |

The motor counts of the X40 and the Air are from shop and guide pages, not from bHaptics.

The Woojer needs nothing from us to play a game's sound: the client opens the system's default output `[C]`
(`mono.engine/audio/src/Device.cpp:153`), and the vest can be that output. That follows from the two facts and
was not tried.

OWO's own warnings `[W]`: 18 and over, not with a pacemaker, not with metal implants or other metal in the upper
body, not during pregnancy, and ask a doctor when unsure. Woojer also says not with a pacemaker, and in
pregnancy only when a physician approves `[W]`.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | rumble effects | `mono.engine/inputactions/include/engine/inputactions/Rumble.hpp` | levels and seconds, at most 5 s and 16 effects a player. The strongest wins, they do not add up | becomes the pad's end of the new mixer |
| K2 | the pad's output | `mono.engine/input/include/engine/input/Rumble.hpp` | told once a frame. Each hold ends by itself after 400 ms, and a stalled world is quiet after 250 ms | the pattern for every output here |
| K3 | the person's strength | `Profile::RumbleStrength` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp` | 0 turns it off. A script may write it | stays for pads. The person's limits live [elsewhere](device-permissions.md#known) |
| K4 | the device bridge | `mono.engine/control/include/engine/control/DeviceBridge.hpp` | a loopback port with a token, four programs | one-way: a program sends samples and hears only refusals. A hello with a member it does not know is refused (`DeviceFeed.cpp:145`), so outputs need feed version 2 |
| K5 | audio output | `mono.engine/audio/include/engine/audio/Device.hpp` | one device, the default one | no choice of output, and no second one |
| K6 | the rule that virtual devices have no output | [virtual-device-service.md](virtual-device-service.md#useful-extensions-and-validation) | scripts cannot claim motors | stays. A program on the bridge may offer an output, a script may not |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does OWO's .NET package run on Linux? | its page names .NET 6 and no system. The C++ SDK is Windows only | a console program that connects to the Windows Visualizer from Linux | no: the program runs on a Windows machine or stays Windows only | open |
| U2 | do 0.1 s steps feel like rain and like a bullet? | it is OWO's shortest sensation | the suit's owner plays 5 recorded effects | no: rain becomes one long, weak, slow sensation | open |
| U3 | may a program that uses the OWO SDK be shipped with ours? | no licence text was found on their pages | ask `devs@owogame.com`, who also hand out the Game ID | no: we ship the source and the person installs the package | open |
| U4 | is a low tone mixed into the game's sound heard as a hum in the headphones? | the vest passes the same sound on | 30, 45 and 60 Hz at 3 levels, by ear | yes: the felt channel goes only to a second output | open |
| U5 | how late is the vest by USB-C and by Bluetooth? | a hit after the bang feels wrong. No figure was found | a click recorded beside the vest | over 80 ms: say so beside the setting | open |
| U6 | how does a PC game reach a TrueGear suit? | their pages show Android and engine plugins only | ask them, or read their Unity plugin's licence and code | no way in: it waits for one | open |

## Model

**Rule:** the game says where and how it feels, the adapter decides which motor, muscle or tone does it, and the
person's limit is applied last.

`HapticEffect` (new):

| field | range | note |
|---|---|---|
| `Zones` | one or more of the 17 below | zero zones is refused |
| `Strength` | 0 to 1 | a share of the person's own [limit](device-permissions.md#the-settings) |
| `Seconds` | above 0, at most 5 | as rumble has it. A held effect has none and lasts until it is stopped |
| `Pitch` | 0 dull to 1 sharp | each adapter maps it to its own frequencies |
| `Attack`, `Release` | 0 to 2 s | the ramps OWO has |
| `Priority` | whole number, 0 by default | for devices that play one thing at a time |

`HapticZone` (new), 17 members: the head, and left and right of hand, arm, chest, stomach, upper back, lower back,
leg and foot.

| zones | pad | OpenXR | OWO | bHaptics, TrueGear | Woojer |
|---|---|---|---|---|---|
| hands | `Low` and `High`, by `Pitch` | that hand | arm of that side | glove or hand piece, else nothing | nothing |
| arms, chest, stomach, back | both motors at half | a tracker on that part, else nothing | the muscle of that name | the motors over that part, sleeves for arms | a tone on that side |
| head, legs, feet | both motors at half | a tracker on that part, else nothing | nothing | visor and foot pieces, else nothing | nothing |

Script calls, on `InputActionService` beside `PlayRumble`: `PlayHaptic` (new) gives a token, `HoldHaptic` (new)
gives one whose strength may change, `StopHaptic` (new) ends it. A helper turns a hit's direction, seen from the
character, into the nearest zones, so a game need not know the body map.

What a device that plays one sensation at a time gets: the effect with the highest priority sets the frequency,
every active effect adds its muscles at its own strength, and an order goes out only when that mix changes. An
entry and an exit wound closer than 0.1 s become one sequence.

Rivals:

- **Pass each vendor's own patterns through.** Best feel on one suit, and a game would be written once for each.
- **Drive everything by sound**, as Woojer does. Works at once for any game, and cannot tell chest from back.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | script or engine | mixer | a copied effect and its token | `inputactions` | tick | no output: the call answers nil, as rumble does |
| map | mix | pad levels | K1 | `inputactions` | tick | the pad is quiet |
| join | mix | OpenXR | strength, frequency, seconds for each hand or tracker | the XR adapter in [vr-system.md](vr-system.md) | frame | stops with the source |
| map | mix | tone | left and right levels, 1 to 250 Hz | `audio` | through its command queue | no felt channel |
| join | mix | program on the bridge | one JSON line: zones with strengths, pitch, seconds left | `control` | frame, on change | the program stops the suit when lines end |
| join | person's settings | every output | switches and limits, after the mixer | [device permissions](device-permissions.md#joins) | every order | off |

Not touched: physics, replication, saves of a world, the server.

**Stops.** All output ends on focus loss, a paused or stalled world, death, a lost connection and the end of the
script that asked. Every order says how long it lasts, at most 0.5 s, and is renewed, so a crash ends it.
The stop key is slice A3 of the [device permissions plan](device-permissions.md#slices).

## Placement

No hot path: at most 16 effects a player, mixed on the tick beside rumble.

## Instruments

Two counters for each output, in the Virtual Devices panel: orders sent and bytes sent.

## Goes away

| old part | disposition | in slice |
|---|---|---|
| the mixing inside `InputActions::Rumble` | replaced by the shared mixer, same answers for `PlayRumble` | H1 |

## Slices

| id | what | done when | command | stop when |
|---|---|---|---|---|
| H1 | effects, zones, mixer, the map to a pad, script calls | P1: the rumble suite passes unchanged. P2: 17 zones each give the row above. P3: 0 orders after a stop | `just test-pr` | the mixer costs over 0.05 ms |
| H2 | a virtual vest: a body in Studio's Virtual Devices panel whose zones light by strength | P4: the three uses above can be told apart in 3 pictures. P5: a closed panel reads nothing | Studio, by eye | it needs a renderer of its own |
| H3 | outputs over the bridge, feed version 2, and a Python program that logs them | P6: a program of version 1 still works. P7: killing the program or the client ends output within 0.5 s | `just device-feed-check`, `just device-feed-fuzz` | version 1 cannot be kept |
| H4 | the OWO program, after U1 and U3 | P8: 10 muscles right in the OWO Visualizer, then 3 effects on a suit with its owner | by hand | U1 and U3 both say no |
| H5 | choice of audio output, and a felt channel from 1 to 250 Hz with its own level | P9: a hit with no sound of its own moves the vest. P10: with the channel off, the mix is the same bytes as today | `just test-pr`, then by hand with a vest | U4 says hum on every setting |
| H6 | OpenXR hands and trackers | P11: left and right are not swapped, and a lost controller stops | by hand, with step N5 of the VR plan | the runtime reports no haptics |
| H7 | bHaptics program, then TrueGear after U6 and Razer by named effects | P12: 32 motors light in the Player's own view, each zone where it should | by hand | bHaptics says no to D3 |

H1 to H3 need no hardware. Slice A1 of the [device permissions plan](device-permissions.md#slices) comes before all
of them. Each maker has a program of its own: the bHaptics agreement allows its SDK only with their hardware `[W]`.

## Not doing

- Medical or force claims. We pass on the maker's warnings beside the switch and link to them.
- Teslasuit: sold to organisations and not to players `[W]`. Skinetic: its site could not be reached.
- Heat, cold and force-feedback gloves, until one is popular and has a way in.

## Sources

[OWO API](https://owo-game.gitbook.io/owo-api),
[OWO for developers](https://owogame.com/owo-for-developers),
[Woojer Vest 4 manual](https://www.woojer.com/pages/vest-4-manual),
[Woojer for games](https://www.woojer.com/pages/gaming-haptics),
[a review of the Vest 4](https://gamespace.com/reviews/living-in-my-gamespace-woojer-vest-4-review/),
[OpenXR 1.1.67](https://registry.khronos.org/OpenXR/specs/1.1/html/xrspec.html),
[bHaptics SDK](https://docs.bhaptics.com/sdk/python/guide) and its
[agreement](https://bhaptics.gitbook.io/license-sdk/),
[TrueGear for developers](https://www.truegear.cn/sdk),
[Razer WYVRN SDK](https://doc.wyvrn.com/docs/wyvrn-sdk/).
