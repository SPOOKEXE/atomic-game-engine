# Device permissions plan

**Status: proposed.** Branch: new. Checked against `8031e3f67` on 2026-12-30. Nothing here is built.

Tags: `[C]` read in our code, `[W]` read on a maker's page, `[U]` asked for, `[G]` a guess with a probe.

## Goal

A person switches on suits, body trackers, hand tracking and eye tracking once, in the engine's own settings,
with their own limits. Only then can a game use them, and a script can ask what it may use `[U]`.

Budget: a query from a script reads one resource and calls no device. A game that asks nothing costs nothing.

Used by the [body haptics plan](body-haptics.md) and the [VR plan](vr-system.md#named-devices). The camera and
microphone switches in the roadmap can become rows of the same page later.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | is one switch for all games enough? | for vibration, trackers and hands, yes. A shock suit and eye tracking also ask once for each game | one switch for everything: a game you just joined may shock you at once |
| D2 | what does `GetSuitMaxShock` answer when the suit is off? | 0, the same as with no suit | a game could see that somebody owns a suit and turned it off, for example for their health |
| D3 | where does the limit for shocks start? | 25 % of what the person set in the maker's own app | higher, and the first game sets the first impression |

Settled by you: suits and the rest are switched on in the engine before a game can use them, and scripts read the
state through calls such as `CanUseSuit` (new) and `GetSuitMaxShock` (new).

## The settings

On the Devices page of the [Escape menu](../escape-menu.md), in the client and in Studio Play. That menu is out of reach of
game scripts and plugins, so its slice E2 comes before A1.

| setting | start | range | says to a game |
|---|---|---|---|
| Vibration: pads, controllers, vests | on | 0 to 100 % | `CanUseVibration` (new), `GetMaxVibration` (new) |
| Shock suit | off | on or off, then for each game: ask, always, never | `CanUseSuit`, `CanUseShock` (new) |
| Strongest shock | 25 % | 0 to 100 % of the maker's own calibration | `GetSuitMaxShock` |
| Longest shock without a rest | 2 s | 0.1 to 5 s | `GetSuitMaxShockSeconds` (new) |
| Places on the body | all on | each of the 17 [zones](body-haptics.md#model) on or off | `GetSuitZones` (new) |
| Body trackers | off | on or off | `CanUseBodyTracking` (new) |
| Hand tracking | off | on or off | `CanUseHandTracking` (new) |
| Eye tracking | off | on or off, then for each game: ask, always, never | `CanUseEyeTracking` (new) |

Headsets, their controllers and pads have no switch: a person puts them on or picks them up. When a device with a
switch connects for the first time, the client says so in one line and names the page. The shock row shows the
maker's warnings and wants a second press.

A saved value that is missing, not a number or out of range is read as off. Zero is off. A strength is always a
share of a limit the maker's app already holds, never volts or milliamperes.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | accessibility settings | `Accessibility` in `mono.engine/inputactions/include/engine/inputactions/Profile.hpp` | dead zones, rumble strength | nothing. **A game may write these** with `SetAccessibility` (`InputActionService.cpp:851`), so no limit here may live in them |
| K2 | a machine-wide file | the pad calibration file beside the input profiles, see [INPUT_ACTIONS.md](../../engine/INPUT_ACTIONS.md) | calibration that every game uses | the new file sits beside it |
| K3 | a host's facts in a world | `scene::DeviceProfile` in `mono.engine/scene/include/engine/scene/characters/Device.hpp` | written by the host, read by scripts, never sent (`Defaults.cpp:396`) | the pattern for what scripts read |
| K4 | input made by scripts | `mono.client/src/ScriptInput.cpp` | reaches the game only, not the client's menus | stays, with a test for this page |
| K5 | input made by tools | `mono.client/src/ControlHooks.cpp` | keys and clicks for the window, menus too | this page takes none of it |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can a click made by a tool be told from a person's at the menu? | K5 | send one with the MCP tool and read its origin at the menu | no: the page works only while no tool is connected | open |
| U2 | which name tells one game from another for "always"? | "always" must not pass to a game with the same title | list what the client knows of a server and a local project at join | no stable name: only "for this session" | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | the file | settings in the host | the table above, with a version | client or Studio | at start and on change | everything off but vibration |
| join | host | world | `BodyDeviceAccess` (new), read-only to scripts | the host | on change and on join | absent: every query answers false or 0 |
| join | settings | outputs | limits, applied after the mixer | the host | every order | off |
| join | settings | tracking and gaze | a source that is off gives no samples | the host | every sample | no device |

Not touched: the server. It cannot see or change any of this. A game can still tell its server what a query
answered, so each answer says as little as it can.

## Model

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

## Placement

No hot path: a handful of values that change when a person changes them.

## Instruments

In the Virtual Devices panel: each switch, the limit in use, and how many orders were lowered or refused by it.

## Goes away

Nothing. The rumble strength of K1 stays for pads, and the vibration limit is applied after it.

## Slices

| id | what | done when | command | stop when |
|---|---|---|---|---|
| A1 | settings, file, page, `BodyDeviceAccess`, the service, with a made-up suit | P1: all 8 settings survive a restart. P2: a damaged file gives everything off but vibration. P3: a script that calls every function and writes every field changes 0 settings. P4: turning a switch off reaches the game in one tick | `just test-pr` | U1 cannot be settled |
| A2 | ask once for each game, for shock and eyes | P5: before an answer the game gets false and 0 orders pass. P6: "never" holds after a restart | `just test-pr` | U2 finds no name |
| A3 | the stop key | P7: 0 orders pass from the press until the person switches it on again, and it works while a script plays the game | `just test-pr` | the key cannot be kept from the game |

A1 comes before any device in the two plans that use this one. The walk: connect the made-up suit, see the line,
open the page, switch it on at 25 %, join a demo, allow it, feel nothing over the limit, press the stop key.

## Not doing

- A script call that opens the page, changes a switch or asks for one. A game may say in its own words where it is.
- Telling a game why the answer is no.
- Age checks. The maker's age limit is shown with its warnings.
