# VR and body devices

**Status: proposed, for v0.29.** Nothing here is built: no headset runtime, no tracker, no suit, no permission. Image
clarity, magnification and the way onto a character's bones come later than v0.29. Checked against `8ef3b6cb4` on
2027-01-02. Permissions and haptics were written on 2026-12-30.

What exists and is used here: `VRService`, `scene::HeadsetState` and two eyes drawn side by side in the
[device emulator](../engine/DEVICE_EMULATOR.md), [virtual devices](../engine/VIRTUAL_DEVICES.md) with their bridge,
[input actions](../engine/INPUT_ACTIONS.md) with `Pose` values, and rumble.

Tags: `[C]` read in our code, `[W]` read on the maker's or Khronos's page, `[U]` asked for, `[G]` a guess with a probe
under Unknown. No headset, tracker or suit was tried for this plan.

**Ids.** `N0` to `N8` are the steps for devices, `A1` to `A3` the slices of permissions, `H1` to `H7` those of haptics,
and stages 1 to 12 are the headset's. `D`, `K`, `U` and `P` count anew in permissions and in haptics, so say which:
"haptics D1", "permissions P3".

## Goal

A person puts on what they own, switches it on once in the engine's own settings with their own limits, and every game
can use it. A game is written once: it reads the same devices, and says once what is felt where, whoever made the
hardware. The world, camera, input, characters, sound and physics are those of the desktop.

| part | what it gives |
|---|---|
| [Named devices](#named-devices) | which headsets, trackers, hands and eyes, how each comes in, and the order of work |
| [Device permissions](#device-permissions) | the switches and limits of a person, and what a script may ask |
| [Body haptics](#body-haptics) | what is felt, on pads, controllers, suits and vests |
| [Headsets](#headsets-session-and-frame) | session, eyes, comfort, calibration, the room, the network |
| [Onto a character](#onto-a-character) | from trackers and fingers to bones |
| [Cameras and landmarks](#cameras-and-landmarks) | optional tracking by a camera, and helpers in Luau |

**Order.** A1 comes before any device. Then N1, N2 and H1 to H3, which need no hardware. Headset stages wait for SDL
3.6.

## Rules for all of it

1. Runtime headers and handles stay in an adapter of the client. None crosses to a world, a save, a script or a message.
2. The server and the headless tools run without a headset runtime or a GPU. The server never sees or changes a
   permission, and never trusts a pose as proof of reach, touch or safety.
3. A device we cannot use says "unavailable". An unknown feature stays unknown, and is not taken for one that is near
   it.
4. Lost tracking, lost focus and a headset taken off let go of what was held, once, and stop what is felt. A pose that
   is lost is never replaced by zero. Coming back needs fresh data and replays no old press.
5. Every queue, list of devices, sample and action has a limit.
6. Poses drawn late, for the newest picture, never write the simulation.
7. What a person owns, how they sit, their sizes and their eyes are private. They stay on the machine, outside saves,
   recordings, messages and shared measurements.
8. No game and no cut scene takes over the head, and no game changes a person's vision or permission settings.

## Named devices

Every popular device is supported. Popular means: a headset with 1 % or more in Valve's survey, and a tracker or
suit that players can buy and that has a way in for a PC program. Checked on 2026-12-30 from public pages. We ran
none of these.

Two rules keep the list short:

- **Support is by standard, not by product.** OpenXR for headsets, controllers and trackers, OSC for trackers
  without it, one program on the device bridge for each maker of suits.
- **Supported means tried.** A device is on the supported list when one person has played with it on a named
  system. Until then it is "should work", because the fallback profile covers it.

The person switches trackers, hands, eyes and suits on in the engine first, see [device
permissions](#device-permissions).

### Headsets

Share is of Steam users with a headset, [November 2026](https://store.steampowered.com/hwsurvey/). These 13 are
93 % of them. "Linux" is the [Linux VR wiki](https://vronlinux.org/docs/hardware/) of 2 December 2026: a grade for
Monado, then SteamVR, or the ways to stream to it.

| Headset | Share | Controller profile, under `/interaction_profiles/` | Linux | Particular to it |
|---|---|---|---|---|
| Quest 3 | 25.8 % | `meta/touch_plus_controller` | WiVRn, Steam Link, ALVR | bare hands through Steam Link |
| Quest 2 | 20.5 % | `oculus/touch_controller` | the same three | |
| Quest 3S | 11.0 % | `meta/touch_plus_controller` | the same three | |
| Valve Index | 9.7 % | `valve/index_controller` | platinum, platinum | squeeze force, trackpad force |
| Steam Frame | 8.8 % | `valve/frame_controller_valve`, with `XR_VALVE_frame_controller_interaction` | not listed | eye gaze through OpenXR. Also runs Linux ARM64, Android and Windows programs itself |
| Pico 4 | 3.8 % | `bytedance/pico4_controller` | WiVRn, Steam Link, ALVR | |
| Rift S | 3.1 % | `oculus/touch_controller` | bronze, bronze | no statement by Meta found on when support ends |
| PlayStation VR2 | 2.3 % | not found, so the fallback | bronze or gold by driver, gold | on a PC Sony supports neither eye tracking, adaptive triggers nor headset vibration |
| HTC Vive | 2.0 % | `htc/vive_controller` | platinum, platinum | trackpad and no stick |
| Windows Mixed Reality | 1.8 % | `microsoft/motion_controller`, `hp/mixed_reality_controller` | gold with the Oasis driver for some | many makers |
| Rift, first model | 1.7 % | `oculus/touch_controller` | silver, silver | controllers jitter with more than one camera |
| Quest Pro | 1.5 % | `meta/touch_pro_controller` | WiVRn, Steam Link, ALVR | eye tracking |
| Bigscreen Beyond | 1.2 % | those of the controllers used with it | gold, gold, with kernel patches | no controllers of its own. The 2e tracks eyes, with patched firmware on Linux |

Under 1 % and covered by a profile or the fallback: Pimax, Vive Pro and Pro Eye (platinum on Linux, eyes through
ReVision), Vive Pro 2, Pico Neo 3, Vive Focus Vision, XR Elite and Cosmos, Varjo Aero. The Vive Pro Eye was asked
for by name, so it gets a row in N8 too.

**The fallback.** `khr/generic_controller` has pose, two buttons, trigger, squeeze, stick and haptics, with no
hardware of its own. A runtime that would pick Touch or Index bindings for an unknown controller has to pick
these when a game suggests neither. The default action map binds it first, and each row above adds only what is
particular to it.

**First hardware target.** Recommended: Quest 3 through SteamVR. With the Quest 2 and 3S it is 57 % of the
headsets, it works from Windows and Linux, and it brings controllers and bare hands. Then the Index or the Steam
Frame, whichever a tester has, then the Rift S that was asked for first.

### Trackers for the body

| Tracker | Way in | Notes |
|---|---|---|
| Vive Tracker 3.0, Tundra | SteamVR, then OpenXR trackers with a role | need base stations |
| Vive Ultimate Tracker | SteamVR through VIVE Hub, on Windows 10 or 11 | up to 5 on one dongle, no base stations |
| SlimeVR | OSC, or its SteamVR driver | the first to do, since it needs no headset |
| HaritoraX | its SteamVR driver, Windows 11 for the 2 Pro | no OSC output found |
| Sony mocopi | its own UDP format, port 12351 by default, 27 joints | the body as a skeleton, not as trackers |
| Quest 3 body tracking | through WiVRn or SteamVR, by the wiki | which extension reaches the game is not known |
| PICO Motion Tracker | `XR_BD_motion_tracker`, paths `tracker1` to `tracker5` | whether it reaches a PC is not known |
| Programs that speak [VMC](https://protocol.vmc.info/english) | OSC, port 39539 by default | bones by name with a quaternion |

That a tracker seen by SteamVR also comes out of its OpenXR with a role is what the extension is for, and has to
be tried for each make.

### Suits and vests

OWO, bHaptics, Woojer, TrueGear and Razer Sensa HD: the [devices of body haptics](#haptics-the-devices).

### Still to ask the person who gave us the first list

Which Oculus Rift, whose body trackers, and whether they would test.

### What stands in the way

`SDL_CreateGPUXRSession` and its swapchains let SDL's GPU interface draw into an OpenXR session. They are in SDL's
main branch and marked for 3.6.0 ([header](https://github.com/libsdl-org/SDL/blob/main/include/SDL3/SDL_openxr.h)).
Our pin is 3.4.22 and has no such header, and there was no 3.6.0 tag on 2026-12-30. The renderer draws only
through SDL's GPU interface, so a headset picture waits for that release, or for the calls carried as a patch.
The [browser client](browser-client.md) waits for the same release: move the pin once for both.

Trackers over OSC, hands, gaze, the emulator and haptics do not wait for it.

### One device for all body trackers

Many sources, one device. `BodyTrackers` (new) is a virtual device definition with a `Pose` for each role, so a game
does not learn where a pose came from:

- **OpenXR.** `XR_HTCX_vive_tracker_interaction` gives a tracker a role path. The roles are `handheld_object`,
  `waist`, `chest`, `camera`, `keyboard`, and left and right of `foot`, `shoulder`, `elbow`, `knee`, `wrist` and
  `ankle`. A role may be unset, change while running, or name two trackers, of which the runtime picks one. The
  persistent path is opaque and stays in the adapter.
- **OSC.** VRChat's format has eight trackers and a head: `/tracking/trackers/1/position` and `/rotation`, three
  floats each, in metres, left-handed with Y up, Euler degrees applied in the order Z, X, Y
  ([page](https://docs.vrchat.com/docs/osc-trackers)). SlimeVR sends it to port 9000 by default
  ([page](https://docs.slimevr.dev/server/osc-information.html)). The numbers carry no role, so the person
  assigns them once.

17 poses fit the limit of 32 values. An OSC tracker has no validity flag: one that stops sending goes stale and
is never held in place. VMC and mocopi send bones: the program on the bridge works the 17 roles out of them.

### Hands and fingers

`XR_EXT_hand_tracking` has 26 joints for each hand. One device for a hand holds 26 poses and leaves 6 values, for
tracked, pinch, grip and the like. Index controllers report how hard they are squeezed. Whether a runtime also
turns their finger sensors into the 26 joints has to be checked on each. `XR_EXT_hand_tracking_data_source`
is there to tell measured fingers from ones worked out of a controller, and the two are never shown as the same.

### Eyes

`XR_EXT_eye_gaze_interaction` gives one gaze pose, not one for each eye. A runtime may give a poorer one, and then
clears the position-tracked flag: use that for effects and never for aiming.

- The specification calls eye data sensitive personal information. It is off until the person allows it, stays
  on the client, is not recorded or sent, and a game asks for it by name.
- Two uses: choosing what one looks at, and sharp drawing only where one looks. OpenXR 1.1 has a view
  configuration with four views for the second, `PRIMARY_STEREO_WITH_FOVEATED_INSET`. Its example draws 75 %
  fewer pixels. It joins the [frame budget](frame-budget.md) of v0.30 and comes after plain stereo.
- Valve names this extension for the Steam Frame
  ([page](https://partner.steamgames.com/doc/steamhardware/steamframe/input)). Which runtimes give gaze for the
  Vive Pro Eye, the 2e and the Quest Pro is unknown. A
  [forum thread](https://community.khronos.org/t/xr-ext-eye-gaze-interaction-questions/111300) says that SteamVR
  2.11 stopped reporting it.

### Order for these devices

Each step names its proof. The delivery stages below keep their numbers.

| id | what | done when | needs |
|---|---|---|---|
| N0 | the switches and queries: slice A1 of the [permissions](#permissions-slices) | its P1 to P4 | nothing |
| N1 | `osc_trackers.py` (new) beside `hand_tracker.py`: OSC trackers into the device bridge, with a recording | 8 trackers move 8 marked parts, a known pose comes out within 1 mm and 0.1 degrees, one that stops goes stale | nothing |
| N2 | `BodyTrackers`, `TrackedHand` and `Gaze` as one shared Luau module of definitions, with assignment and mount offsets | the same game script runs from the recording, the emulator and a live source | N1 |
| N3 | emulator: more headset classes, trackers, gaze and fingers ([plan](input.md#emulator-more-headset-classes-and-body-devices)) | each device above that has a pose can be played without owning it | N2 |
| N4 | stages 1 and 2 on the first hardware target | both eyes drawn, right way round, and a clean end when the headset sleeps | SDL 3.6, a headset |
| N5 | stages 3 and 4, with the controller profiles of the table | each control of one real controller seen once, and each other profile marked as not tried | N4 |
| N6 | trackers, hands and gaze from OpenXR into the devices of N2 | the script of N2 runs unchanged | N5, trackers |
| N7 | VMC and mocopi in the program of N1 | a recording of each moves the same body | N1 |
| N8 | a table of what was tried: device, system, runtime, date | 14 headsets have a row, tried or "should work" | testers |

## Device permissions

A person switches on suits, body trackers, hand tracking and eye tracking once, in the engine's own settings,
with their own limits. Only then can a game use them, and a script can ask what it may use `[U]`.

Budget: a query from a script reads one resource and calls no device. A game that asks nothing costs nothing. There is
no hot path: a handful of values that change when a person changes them. The camera and microphone switches in the
roadmap can become rows of the same page later.

Instruments, in the Virtual Devices panel: each switch, the limit in use, and how many orders were lowered or refused
by it. Nothing goes away: the rumble strength of K1 stays for pads, and the vibration limit is applied after it.

### Permissions: decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | is one switch for all games enough? | for vibration, trackers and hands, yes. A shock suit and eye tracking also ask once for each game | one switch for everything: a game you just joined may shock you at once |
| D2 | what does `GetSuitMaxShock` answer when the suit is off? | 0, the same as with no suit | a game could see that somebody owns a suit and turned it off, for example for their health |
| D3 | where does the limit for shocks start? | 25 % of what the person set in the maker's own app | higher, and the first game sets the first impression |

Settled by you: suits and the rest are switched on in the engine before a game can use them, and scripts read the
state through calls such as `CanUseSuit` (new) and `GetSuitMaxShock` (new).

### Permissions: the settings

On the Devices page of the [Escape menu](escape-menu.md), in the client and in Studio Play. That menu is out of reach of
game scripts and plugins, so its slice E2 comes before A1.

| setting | start | range | says to a game |
|---|---|---|---|
| Vibration: pads, controllers, vests | on | 0 to 100 % | `CanUseVibration` (new), `GetMaxVibration` (new) |
| Shock suit | off | on or off, then for each game: ask, always, never | `CanUseSuit`, `CanUseShock` (new) |
| Strongest shock | 25 % | 0 to 100 % of the maker's own calibration | `GetSuitMaxShock` |
| Longest shock without a rest | 2 s | 0.1 to 5 s | `GetSuitMaxShockSeconds` (new) |
| Places on the body | all on | each of the 17 [zones](#haptics-model) on or off | `GetSuitZones` (new) |
| Body trackers | off | on or off | `CanUseBodyTracking` (new) |
| Hand tracking | off | on or off | `CanUseHandTracking` (new) |
| Eye tracking | off | on or off, then for each game: ask, always, never | `CanUseEyeTracking` (new) |

Headsets, their controllers and pads have no switch: a person puts them on or picks them up. When a device with a
switch connects for the first time, the client says so in one line and names the page. The shock row shows the
maker's warnings and wants a second press.

A saved value that is missing, not a number or out of range is read as off. Zero is off. A strength is always a
share of a limit the maker's app already holds, never volts or milliamperes.

### Permissions: known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | accessibility settings | `Accessibility` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp` | dead zones, rumble strength | nothing. **A game may write these** with `SetAccessibility` (`InputActionService.cpp:851`), so no limit here may live in them |
| K2 | a machine-wide file | the pad calibration file beside the input profiles, see [INPUT_ACTIONS.md](../engine/INPUT_ACTIONS.md) | calibration that every game uses | the new file sits beside it |
| K3 | a host's facts in a world | `scene::DeviceProfile` in `mono.engine/scene/include/engine/scene/characters/Device.hpp` | written by the host, read by scripts, never sent (`Defaults.cpp:396`) | the pattern for what scripts read |
| K4 | input made by scripts | `mono.client/src/ScriptInput.cpp` | reaches the game only, not the client's menus | stays, with a test for this page |
| K5 | input made by tools | `mono.client/src/ControlHooks.cpp` | keys and clicks for the window, menus too | this page takes none of it |

### Permissions: unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can a click made by a tool be told from a person's at the menu? | K5 | send one with the MCP tool and read its origin at the menu | no: the page works only while no tool is connected | open |
| U2 | which name tells one game from another for "always"? | "always" must not pass to a game with the same title | list what the client knows of a server and a local project at join | no stable name: only "for this session" | open |

### Permissions: joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | the file | settings in the host | the table above, with a version | client or Studio | at start and on change | everything off but vibration |
| join | host | world | `BodyDeviceAccess` (new), read-only to scripts | the host | on change and on join | absent: every query answers false or 0 |
| join | settings | outputs | limits, applied after the mixer | the host | every order | off |
| join | settings | tracking and gaze | a source that is off gives no samples | the host | every sample | no device |

Not touched: the server. It cannot see or change any of this. A game can still tell its server what a query
answered, so each answer says as little as it can.

### Permissions: model

**Rule:** the person's settings are applied by the host at the device, and a script only reads the result.

A game that never asks is still limited: `CanUseShock` is for choosing what to show, not the lock.

The calls are on one client service, `BodyDeviceService` (new), and take an optional local player:

```text
CanUseSuit()             a suit or vest is connected and switched on, of any sort
CanUseShock()            one that shocks, on, and allowed for this game
CanUseVibration()        CanUseBodyTracking()  CanUseHandTracking()  CanUseEyeTracking()
GetSuitMaxShock(zone?)   0 to 1. 0 when CanUseShock is false or the zone is off
GetSuitMaxShockSeconds() GetMaxVibration()  GetSuitZones()
AccessChanged            fires when any answer changes, also in the middle of a game
```

Anything electric counts as a shock, whoever made it: OWO, and the two electric points of a TrueGear suit.
Asking for more than a limit is not an error: it plays at the limit. Asking for what is off answers nil.

Rivals:

- **The game asks for a permission**, as phones do. Games would ask on the first screen and people would press yes.
- **Each maker's app is the only lock.** It has no list of our games, and tells us nothing to pass on.

### Permissions: slices

| id | what | done when | command | stop when |
|---|---|---|---|---|
| A1 | settings, file, page, `BodyDeviceAccess`, the service, with a made-up suit | P1: all 8 settings survive a restart. P2: a damaged file gives everything off but vibration. P3: a script that calls every function and writes every field changes 0 settings. P4: turning a switch off reaches the game in one tick | `just test-pr` | U1 cannot be settled |
| A2 | ask once for each game, for shock and eyes | P5: before an answer the game gets false and 0 orders pass. P6: "never" holds after a restart | `just test-pr` | U2 finds no name |
| A3 | the stop key | P7: 0 orders pass from the press until the person switches it on again, and it works while a script plays the game | `just test-pr` | the key cannot be kept from the game |

A1 comes before any device in the two plans that use this one. The walk: connect the made-up suit, see the line,
open the page, switch it on at 25 %, join a demo, allow it, feel nothing over the limit, press the stop key.

### Permissions: not doing

- A script call that opens the page, changes a switch or asks for one. A game may say in its own words where it is.
- Telling a game why the answer is no.
- Age checks. The maker's age limit is shown with its warnings.

## Body haptics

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

No hot path: at most 16 effects a player, mixed on the tick beside rumble. Instruments: two counters for each output,
in the Virtual Devices panel: orders sent and bytes sent.

### Haptics: decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | how do we reach the OWO suit? | a small program beside the game, fed by the device bridge | linking their C++ SDK works on Windows only `[W]`, and we found no licence that lets us ship it |
| D2 | what becomes of `PlayRumble`? | it stays as the call for the motors of one pad, and shares the new mixer | removing it breaks scripts written for v0.28 |
| D3 | may we use the bHaptics SDK? | yes, in a small program kept apart from the engine's source | their agreement forbids putting the SDK under an open-source licence, and helping to build software like their Player or Designer `[W]`. Ask them before the engine ships its own effect editor |

Settled by you: every popular suit and vest is supported, and the person switches them on in the engine before a
game can use them. The switches, limits and script queries are the [device permissions](#device-permissions).

Assumed, say if wrong: effects are local to one client and never decide anything; a server asks for one by a
remote, as it does for rumble; nothing is saved but the person's strengths and choices.

### Haptics: the devices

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

### Haptics: known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | rumble effects | `mono.engine/inputactions/include/engine/inputactions/Rumble.hpp` | levels and seconds, at most 5 s and 16 effects a player. The strongest wins, they do not add up | becomes the pad's end of the new mixer |
| K2 | the pad's output | `mono.engine/input/include/engine/input/Rumble.hpp` | told once a frame. Each hold ends by itself after 400 ms, and a stalled world is quiet after 250 ms | the pattern for every output here |
| K3 | the person's strength | `Profile::RumbleStrength` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp` | 0 turns it off. A script may write it | stays for pads. The person's limits live [elsewhere](#permissions-known) |
| K4 | the device bridge | `mono.engine/control/include/engine/control/DeviceBridge.hpp` | a loopback port with a token, four programs | one-way: a program sends samples and hears only refusals. A hello with a member it does not know is refused (`DeviceFeed.cpp:146`), so outputs need feed version 2 |
| K5 | audio output | `mono.engine/audio/include/engine/audio/Device.hpp` | one device, the default one | no choice of output, and no second one |
| K6 | the rule that virtual devices have no output | [input plan](input.md#rules-that-bind-what-is-missing) | scripts cannot claim motors | stays. A program on the bridge may offer an output, a script may not |

### Haptics: unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does OWO's .NET package run on Linux? | its page names .NET 6 and no system. The C++ SDK is Windows only | a console program that connects to the Windows Visualizer from Linux | no: the program runs on a Windows machine or stays Windows only | open |
| U2 | do 0.1 s steps feel like rain and like a bullet? | it is OWO's shortest sensation | the suit's owner plays 5 recorded effects | no: rain becomes one long, weak, slow sensation | open |
| U3 | may a program that uses the OWO SDK be shipped with ours? | no licence text was found on their pages | ask `devs@owogame.com`, who also hand out the Game ID | no: we ship the source and the person installs the package | open |
| U4 | is a low tone mixed into the game's sound heard as a hum in the headphones? | the vest passes the same sound on | 30, 45 and 60 Hz at 3 levels, by ear | yes: the felt channel goes only to a second output | open |
| U5 | how late is the vest by USB-C and by Bluetooth? | a hit after the bang feels wrong. No figure was found | a click recorded beside the vest | over 80 ms: say so beside the setting | open |
| U6 | how does a PC game reach a TrueGear suit? | their pages show Android and engine plugins only | ask them, or read their Unity plugin's licence and code | no way in: it waits for one | open |

### Haptics: model

**Rule:** the game says where and how it feels, the adapter decides which motor, muscle or tone does it, and the
person's limit is applied last.

`HapticEffect` (new):

| field | range | note |
|---|---|---|
| `Zones` | one or more of the 17 below | zero zones is refused |
| `Strength` | 0 to 1 | a share of the person's own [limit](#permissions-the-settings) |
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

### Haptics: joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | script or engine | mixer | a copied effect and its token | `inputactions` | tick | no output: the call answers nil, as rumble does |
| map | mix | pad levels | K1 | `inputactions` | tick | the pad is quiet |
| join | mix | OpenXR | strength, frequency, seconds for each hand or tracker | the [XR adapter](#headsets-session-and-frame) | frame | stops with the source |
| map | mix | tone | left and right levels, 1 to 250 Hz | `audio` | through its command queue | no felt channel |
| join | mix | program on the bridge | one JSON line: zones with strengths, pitch, seconds left | `control` | frame, on change | the program stops the suit when lines end |
| join | person's settings | every output | switches and limits, after the mixer | [device permissions](#permissions-joins) | every order | off |

Not touched: physics, replication, saves of a world, the server.

**Stops.** All output ends on focus loss, a paused or stalled world, death, a lost connection and the end of the
script that asked. Every order says how long it lasts, at most 0.5 s, and is renewed, so a crash ends it.
The stop key is slice A3 of the [device permissions](#permissions-slices).

### Haptics: goes away

| old part | disposition | in slice |
|---|---|---|
| the mixing inside `InputActions::Rumble` | replaced by the shared mixer, same answers for `PlayRumble` | H1 |

### Haptics: slices

| id | what | done when | command | stop when |
|---|---|---|---|---|
| H1 | effects, zones, mixer, the map to a pad, script calls | P1: the rumble suite passes unchanged. P2: 17 zones each give the row above. P3: 0 orders after a stop | `just test-pr` | the mixer costs over 0.05 ms |
| H2 | a virtual vest: a body in Studio's Virtual Devices panel whose zones light by strength | P4: the three uses above can be told apart in 3 pictures. P5: a closed panel reads nothing | Studio, by eye | it needs a renderer of its own |
| H3 | outputs over the bridge, feed version 2, and a Python program that logs them | P6: a program of version 1 still works. P7: killing the program or the client ends output within 0.5 s | `just device-feed-check`, `just device-feed-fuzz` | version 1 cannot be kept |
| H4 | the OWO program, after U1 and U3 | P8: 10 muscles right in the OWO Visualizer, then 3 effects on a suit with its owner | by hand | U1 and U3 both say no |
| H5 | choice of audio output, and a felt channel from 1 to 250 Hz with its own level | P9: a hit with no sound of its own moves the vest. P10: with the channel off, the mix is the same bytes as today | `just test-pr`, then by hand with a vest | U4 says hum on every setting |
| H6 | OpenXR hands and trackers | P11: left and right are not swapped, and a lost controller stops | by hand, with step N5 | the runtime reports no haptics |
| H7 | bHaptics program, then TrueGear after U6 and Razer by named effects | P12: 32 motors light in the Player's own view, each zone where it should | by hand | bHaptics says no to D3 |

H1 to H3 need no hardware. Slice A1 of the [device permissions](#permissions-slices) comes before all
of them. Each maker has a program of its own: the bHaptics agreement allows its SDK only with their hardware `[W]`.

### Haptics: not doing

- Medical or force claims. We pass on the maker's warnings beside the switch and link to them.
- Teslasuit: sold to organisations and not to players `[W]`. Skinetic: its site could not be reached.
- Heat, cold and force-feedback gloves, until one is popular and has a way in.

### Haptics: sources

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

## Headsets: session and frame

The adapter lives in the client, beside the window. Do not make a module for it before it has real dependencies.

- Open the instance, session, space and swapchains after a runtime and a view configuration were found. Keep asking for
  events while idle. On `READY`, begin the session, then the frame loop. On `STOPPING`, leave the loop, end the session,
  and go back to events. On `EXITING` or `LOSS_PENDING`, give everything back and leave or recover
  ([specification](https://registry.khronos.org/OpenXR/specs/1.1-khr/html/xrspec.html)).
- A frame: wait for its time and begin it. If a picture is wanted, ask for the poses and fields of view of the time it
  will be seen, take the images, draw, give the images back. End the frame also when nothing was drawn.
- Every way out of a failure gives back what was taken.
- Each eye is a view with the runtime's own pose and lopsided field of view. What is submitted must describe what was
  drawn with ([rendering
  chapter](https://github.com/KhronosGroup/OpenXR-Docs/blob/main/specification/sources/chapters/rendering.adoc)). One
  camera drawn twice is not two eyes. Mirrors and portals may use the engine's own projection.
- The camera of the game stays one shared view. The adapter gives copied eye data, and is no second camera controller.
  The [camera plan](camera-and-feel.md) owns the seam. The screen on the desk is another reader of it.
- **Scale has to be settled first.** `HeadsetState` and the emulator count in studs of 0.28 m (`Device.hpp`,
  `DeviceEmulator.hpp`). The engine says metres everywhere else, and its character is 5 m tall
  (`Characters.hpp`, `CHARACTER_HEIGHT`). A runtime gives true metres. One number must say how many units of a world a
  metre of the room is, and comments must stop naming two units.

## Headsets: tracked sources

A device, a tracked source, a role on the body and a bone are four different things. A source is one pose or one set of
joints. Its role is given by the person, and a bone by the rig.

- A provider lists its devices, sources, joints and actions within limits. What is over them is refused with a message.
- A device may have any mix of buttons, axes, poses, joints and outputs. Nothing assumes two controllers, a left and a
  right slot, or the eight pads of `ControllerState`.
- A sample is a copy: source, version of its schema, number, the provider's time and the engine's, generation of the
  origin, and a pose or named joints. Each pose says by itself whether its position and its turn are valid, and whether
  they are tracked or guessed. Confidence and speed are there only if the provider measures them.
- Only finite numbers and turns of length one. Times of two clocks are compared only after they were brought to one.
  Samples of two sources join only when their space, clock and origin are known to agree.
- A new centre or origin is one event with a new generation. Older samples are refused, and mounts measured against the
  old origin are checked again.
- After a loss, a role comes back by itself only when the source is surely the same. Two trackers of one model that
  cannot be told apart wait for the person. The order in which they were found never says left or right.
- People who share a machine have lists, calibration, origins and queues of their own. One source drives one person.
- The same seam has a made-up provider for tests, without a runtime.

Buttons and sticks go through [input actions](../engine/INPUT_ACTIONS.md), not beside them.

## Headsets: comfort and control

- where a runtime lacks the generic profile of the table above, `khr/simple_controller` is what is left to bind;
- aim by the head or by a controller, either hand, with an offset for the held thing;
- turning by steps, or smoothly, and a start that is comfortable;
- teleport or walking where a game says it supports them, seated or standing;
- pause, centre anew, and what happens when the headset is taken off. The game says how to go on;
- a cut scene may move what the person stands on, in small bounds. It keeps the head free and can be skipped.

## Headsets: what is seen

**Clarity for each eye.** For people to whom one picture looks softer. Two controls, linked at the start, with zero for
neutral, a preview for each eye and one for both. First a limited clarity filter, readable text and no depth of field.
A different size for each eye is an extra that is off, because it can stop the two pictures from joining.

These are software. They cannot move a headset's focus or replace glasses, and the page says so. No value is turned into
dioptres. Real focus of a lens is offered only where a runtime has it ([comfort
guide](https://learn.microsoft.com/en-us/windows/mixed-reality/design/comfort)). Eye distance, size of the world and the
head's pose are never bent to imitate lenses.

**Magnifying.** Interface and world are two controls. 1.0 is neutral, one press goes back to it, and both eyes are
linked. A glass over a part of the view keeps the outer projection. A narrower field of view alone shows less and does
not magnify. Magnifying the whole world is an experiment: it comes last, is off, and goes if people feel ill.

**The calibration page** opens from the menu and comes back to the game. It has a still grid, text of high contrast, and
marks near, middle and far. Left eye, right eye, then both, with cancel, reset, save and restore. Its presses do not
reach the game, and the world of others goes on. It names the runtime's own page for eye distance and fit.

**What is kept**, in a file on the machine with a version: linked or not, the values for each eye, the two magnifiers,
depth of field, text, and which runtime and view it was made for. Another runtime or a broken number gives neutral and
asks again. The old values are not thrown away. A game may ask whether a player is ready, and nothing more.

## Headsets: the room and the network

- Where the floor and the origin are is a fact of the session with a generation. Centring anew is an event with a copy
  for whoever needs it. Moving in the game changes the game's side of that map and never the person's place.
- Use the runtime's boundary where it has one. An avatar or a guessed room is not a safety system, and the boundary is
  no collider.
- The server checks who drives, versions, order of ticks, finite numbers, reach, rate and movement. Others get poses
  only as few, limited targets with their validity, drawn between ticks. Names of trackers, roles and mounts are never
  sent.
- A recording keeps the samples the ticks used.

**First game to try it in:** a small range of our own for two players: aim, offsets of the weapon, either hand,
reloading, haptics, sound in space, lost tracking, the boundary, and a lost connection.

## Onto a character

The pose side is [tracked character poses](characters.md#tracked-character-poses): `TrackingRigProfile` (new)
and `TrackingBinding` (new) over the `RetargetProfile` we have. This plan gives targets with names, and never touches a
bone. Author's data and a person's calibration are two things.

| Source | Target | For example on the rig |
|---|---|---|
| headset | head | the head and its chain |
| waist tracker | pelvis | hips |
| foot tracker | place of the foot | ankle, or the foot's target |
| wrist tracker or grip of a controller | wrist and hand | wrist joint and hand target |
| measured fingers | finger joints | the chains of thumb and fingers |

- **Few trackers do not give a skeleton.** A head and two hands say nothing of elbows or legs. The rest comes from
  limited solving, lengths of the rig and the animation under it, and is never called measured. Fingers are never made
  up from a grip and shown as tracked. Rules for which source wins are written down and give the same answer every time.
- **Calibration:** show the source and the slot it would fill. The person confirms, swaps or leaves it empty, stands or
  sits in a known pose, moves each limb once, and then accepts, cancels or resets. Cancel keeps the old one. Mount
  offset, size of the person, scale of movement and scale of the view are four values. After another rig, device, schema
  or origin it is asked again, never applied in silence.
- **Loss**, by target: fade to the animation, hold the last pose for a moment while marked invalid, or switch off what
  depends on it. Turn alone may still be used when only the place is lost. Grabbing, pointing and touching end once.
  Death, ragdoll and another driver clear it all. When it is back, the character does not jump.

## Cameras and landmarks

`hand_tracker.py` already brings MediaPipe's hands in over the bridge. Missing are:

- **Helpers as Luau modules** beside those of N2: names of landmarks, joint frames from points, gestures with a gap
  between on and off, calibration, and made-up or recorded feeds. They take plain landmarks, so a project can bring its
  own detector. A filter says how much delay it adds and starts anew after a loss. A bone of no length gives no turn
  instead of a number that is not one.
- **A camera and a detector inside the engine**, optional and behind an interface of ours. Before one is chosen:
  systems, licences of the model and the library, memory, and the measured delay of taking the picture, working it out,
  filtering and reaching the tick. MediaPipe is a candidate and not chosen. It may not hold up a tick, results that are
  late are dropped, and a replay needs neither camera nor model.

A hand seen by a camera has a shape and no place in the room. A wrist in the world needs a calibrated way to find it.
Mirroring, left and right, and which hand is whose are rules of the adapter, and the order of a detector's list is not
one. Making a virtual device does not open a camera: that is a permission of its own. Pictures stay on the machine.

## Headset stages

N4 to N6 above name these. The rest follows.

| stage | what |
|---|---|
| 1 | find out which systems, runtimes and graphics bindings work, and what their licences ask |
| 2 | an adapter that opens a session, finds the eyes, draws an empty scene, and ends cleanly |
| 3 | eyes through the camera and renderer we have, each with its own pose and field of view to the end |
| 4 | XR controls into input actions and the character's intent, letting go on a loss, a generation for the centre, comfort settings |
| 5 | the contract of tracked sources for the XR adapter: limits, handles, samples, origin, capabilities |
| 6 | a tracker and a source of finger joints from a runtime that has them. Apart from it, try a camera and the Luau helpers |
| 7 | `TrackingRigProfile` and `TrackingBinding`, with a character and no headset |
| 8 | the person's calibration: which source is what, mounts, a short movement, and asking again after a change |
| 9 | the page and file for clarity, with a preview for each eye |
| 10 | on real hardware: assigning, mounts, bones, losing a part, coming back, changing source. Only what was tried is claimed |
| 11 | the range for two, with a headless server |
| 12 | magnifying the whole world, only after both eyes and comfort are right, and removed if the evidence is poor |

**Proof.** Without a headset: lopsided projections and what was submitted agree, old handles and origins are refused,
two like trackers ask, letting go happens once, the file survives a new version, and the script of N2 runs from a
recording. With one: whether pictures join, whether it is comfortable, and the boundary. A program that starts proves
nothing about eyes. A row says device, runtime and version, system, date, and each thing that was tried.

**Instruments.** Runtime, view configuration, state, size and format of the images, late and dropped frames. Time
waiting for the runtime apart from ours, and the cost of each eye. Sources, roles, versions, age of a sample, and what
was refused. Delay from camera to tick for a detector. Exact mounts and vision values are not in it.

## To study

Far Cry VR, and Warhammer 40,000: Space Marine VR - Defenders of Avarax, both at Zero Latency Adelaide `[U]`. Recordings
from a player's eyes are still to come. Write down the time, the action, steps of the person against steps in the game,
cues, comfort, and what we lack. A recording proves no delay, and nothing about the headset or the code.
