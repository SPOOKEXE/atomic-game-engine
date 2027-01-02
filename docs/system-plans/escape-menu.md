# Escape menu plan

**Status: proposed.** Branch: modernise. Checked against `5f95eb557` on 2026-12-30. Nothing here is built.

Tags: `[C]` read in our code, `[U]` asked for, `[G]` a guess with a probe.

## Goal

Escape opens one engine menu in the client and in Studio Play, where a player changes ray tracing, upscaling,
quality and the rest while the game runs. It is written in scripts, at a level above every game script and every
Studio plugin: neither can read, change, cover or close it `[U]`.

| budget | limit | scene, machine, build | today |
|---|---|---|---|
| closed menu, each frame | 0 draws, 0 script steps, under 0.01 ms | Forest demo, release client | not measured |
| open menu, each frame | under 0.5 ms on the CPU | the same | not measured |
| Escape to first picture | under 100 ms the first time, the next frame after that | the same | not measured |

The limits are guesses `[G]` until slice E1 measures them.

"Client/server" here means: the menu works in a local world and on a client that joined a server. The server
program has no screen and gets no menu, and no server can see or change what a player chose.

## Decisions for you

None open. Settled by you on 2026-12-30:

| # | question | answer |
|---|---|---|
| D1 | may a player override what the game chose, such as its ray tracing? | yes, always, and a game cannot lock a row. When a player turns something off, the game may name what is drawn instead, and the engine has a default |
| D2 | may a game know what the player chose? | only what is really drawn, as `Lighting.RenderingProfile` answers now. No list of settings |
| D3 | does the game stop while the menu is open? | no. It gets no input, and sees `GuiService.MenuIsOpen`, as now |

Also settled: scripted, at a level of its own above the others. This plan calls the level `Engine` (new).

Assumed, say if wrong: Studio Play keeps its own saved values, so a test at low quality does not change how you play.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | the client's menu | `mono.client/src/SettingsMenu.cpp`, drawn from `mono.client/src/Client.cpp:4782` | 9 built-in rows, the game's rows, resume, quit. Keyboard only, bitmap font | replaced |
| K2 | Studio's menu | `Editor::DrawClientSettings` in `mono.studio/src/Interface.cpp:2951`, on Escape through `Keybinds.cpp:61` | the same switches a second time, as an ImGui window | replaced |
| K3 | controls page | `mono.client/src/ControlsMenu.cpp` | rebinding and accessibility, saved by `ProfileKeeper` | its logic stays, its drawing moves |
| K4 | the game's own rows | `gui::SettingsMenuActionsOf`, filled by `SettingsService:SetMenuAction` | 12 rows of 64 bytes, client scripts only | nothing |
| K5 | who a script is | `ScriptOrigin` and `CapabilitiesFor` in `mono.engine/script/include/engine/script/Runtime.hpp` | two origins, `Game` and `Plugin`. Content cannot raise its own | a third origin |
| K6 | functions a host gives a script | `HostSurface` in `mono.engine/script/include/engine/script/Host.hpp` | the way plugins call Studio, in both languages. `SetHost` refuses a machine without `PluginHost` | also takes `Engine` |
| K7 | scripted engine interface | `mono.client/src/DefaultChat.cpp` | proof that a shipped script can be a real interface | nothing. It lives in the game's tree, so **a game can edit it**: not the pattern to copy |
| K8 | a second `Universe` in one process | `mono.studio/src/RobloxImport.cpp:3013` builds one while the editor's is open | worlds that the first one cannot name | nothing |
| K9 | the interface pass | `render::InterfacePass::Submit` | one compiled list for each pass, kept until it changes | the frame takes two, in order |
| K10 | a player's own choice | `scene::LocalRenderingProfile`, `scene::LocalUpscaleOptions` | read before the world's, never saved or sent | **game scripts write these**, so they cannot be the player's |
| K11 | what a client can set | `client::Options` in `mono.client/include/client/Options.hpp` | every flag | no code in `mono.client` was found that saves it, so a choice ends with the program |

A fault found on the way: a focused `TextBox` gets Escape before the menu (`mono.client/src/Client.cpp:3264`). A game that takes the
focus back each frame can keep the menu from opening. This is read from the code and not tried.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what do a second `Universe` and one Luau machine cost to start and to keep? | the budgets | build both in a release client, 20 runs, time and memory | over 100 ms: start it in the background after the first frame | open |
| U2 | can two interface passes share a frame without a second upload while both are still? | the open budget | submit two unchanged lists, count uploaded bytes | no: join the two lists before the pass | open |
| U3 | which profiles run on which device? | a row must say why it is grey | ask the renderer on each backend that CI has, and in the browser | no answer to ask for: try it, and go back when it fails | open |
| U4 | what happens to a game with a frame of its own? | the ray tracing row would replace the author's picture | set the profile in a flat game and in one with its own graph | it breaks: the row is grey there and says so | open |
| U6 | can the host tell from a frame whether it traces rays, also inside a subgraph? | the fallback rule | start from the node kinds that `mono.engine/render/src/pipeline/PipelineCompiler.cpp:248` already tests, and walk the compiled graph of the five shipped frames and of one with a hidden tracing node | no: the author's frame carries a mark, and one without it counts as tracing | open |
| U5 | where can the browser client keep a file? | no storage code was found for it | write and read one value over a reload | nowhere: values last as long as the page | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | file | `PlayerSettings` (new) | values by name, with a version | the host | at start | that row at its start value |
| join | `PlayerSettings` | renderer, sound, layout | the value that wins | the host | on change, before the next frame | game's choice |
| join | `PlayerSettings` | the game's world | `PlayerGraphics` (new), a resource of `scene` with no property or function that writes it | the host | on change and on join | game's choice |
| join | host | menu scripts | rows as copied values, through `HostSurface` | the host | on open and on change | the fallback menu |
| join | menu scripts | host | `set`, `reset`, `resume`, `quit`, `press game row` | the host checks each | on a press | refused, row unchanged |
| join | game | menu | its rows, as copied text | the game | each frame while open | no rows |
| side | host | game | `GuiService.MenuIsOpen`, and all input released | the host | on open and close | as now |

Not touched: the server, replication, world files, and the public script API.

## Model

**Rule:** the menu lives where no game and no plugin has a handle, and only the host can put a script there.

```text
Universe of the game                    Universe of the engine (new)
  world: game scripts, plugins            world "menu": ScreenGui, engine scripts
        |  interface list                        |  interface list
        v                                        v
      pass 1  ----------------------------->  pass 2, on top  -> window or Studio panel

  PlayerSettings (host) <--- HostSurface ---  menu scripts
        '--- PlayerGraphics ---> game's world (read by the renderer only)
```

Three walls:

1. **No handle.** A game script and a plugin start from `game`, which is their own world. The menu is in another
   `Universe`, so no path, name, tag, signal or message reaches it. Explorer and the MCP tools list the first one only.
2. **No capability.** `ScriptOrigin::Engine` (new) grants `ScriptCapabilities::Engine` (new). `CapabilitiesFor` gives
   it to no other origin, and the manifest reader in `DataScriptPackage.cpp` does not learn its name.
3. **No source.** The menu's scripts are compiled into the program. They are not read from a game, a plugin folder
   or the assets folder.

"Higher" does not mean it can reach down. The menu scripts get no handle to the game's world either: a game's label is
text to them, so a game cannot send them code or an instance. They hold `World` and `Input` of their own world and
nothing for the network, stores or teleports.

What the walls do not stop, and we say so in [the security page](../SECURITY_SURFACE.md):

- A game can draw a picture that looks like the menu. It changes nothing. Escape always opens the real one on top.
- A C++ Studio plugin is native code in the same process. No script level holds it.
- The person at the machine, who may change their own files.

**Escape always works.** The first press may let go of a text box. A second within one second opens the menu whatever
the game does with its focus. While it is open the pointer is free, and no key, click, touch or pad press reaches the game.

**Who wins:** command line, then the player, then the game's client script, then the server's world.

**What is drawn when a player turns ray tracing off**, first that fits:

1. The game's own frame, if it traces no rays. Off then changes nothing.
2. The frame the game names in `Lighting.RenderingFallback` (new), saved and replicated like `RenderingProfile`.
3. `RasterUpscaled`, or `DefaultPBR` where that cannot run.

A fallback that traces rays itself is passed over, with one warning for the author, so a game can shape the
alternative and never undo the choice. In Studio the setting is a dropdown in both
panels, drawn by the one that `RenderingProfile` has, and it lists only frames without rays: the engine's and the
game's own. A script writes a member of `Enum.RenderingProfile`, the enum of `RenderingProfile` itself, which a game's
own frames join when its set loads. The same rule serves a device that cannot trace. With the fallback an author can
light a hall that would be nearly black without rays. Upscaler and quality need no fallback: off is the full size, and
a level only scales what the game asked for.

Rivals:

- **A `ScreenGui` in the game's world with a lock on it.** Every function that finds, lists, clones or destroys an
  instance needs a check, in two languages, for ever. One that is missed is a hole.
- **C++ or ImGui.** Closed by nature, but you asked for scripts, and ImGui would mean a second look, a second touch
  and pad path, and more to load in the browser.
- **A new script service for settings.** Games would see the name and try it. `HostSurface` shows them nothing.

### The settings

One table in C++ (`PlayerSettings`): name, page, type, range, start, when it applies, and why it is grey. The menu, the
file, the command line and Studio all read it. "As today" and the profile change while it runs now `[C]`. Every other "now" is a guess until E2 proves it `[G]`.

| page | setting | choices | applies |
|---|---|---|---|
| Graphics | Ray tracing | Game's choice, Off, Performance, Quality, Path traced | now, `RenderingProfile` |
| Graphics | Upscaler, drawn size, shown size | what `UpscalerChoicesOf` gives, with its reasons | now, as today |
| Graphics | Quality | Game's choice, Low, Medium, High. Scales plant, shadow and impostor distances | slice E4 |
| Graphics | Automatic quality, frame rate to hold | an extra choice of the Quality row; the display's rate, or 60 to 240. A row set by hand stays as set | with [frame budget](frame-budget.md) |
| Graphics | Bounced light | Game's choice, Off, Low, Medium, High | with slice L8 of [live light](live-light.md) |
| Graphics | Model detail, model memory | Low to Ultra; 256 to 1,024 MiB, 512 at first | with [cluster geometry](cluster-geometry.md) |
| Graphics | Light cleaner | Game's choice, Classic, Network small, Network, Ray Reconstruction | with slice N3 of [neural picture](neural-picture.md) |
| Graphics | Trained finish | Game's choice, Off | with slice N6 of neural picture, if it is built |
| Graphics | Particles, post processing | on, off | now, as today |
| Graphics | Texture detail | memory in MiB, and sharpness at low angles from 1 to 16 | at next start until proved live |
| Display | Vertical sync, most frames a second | on, off. 30 to 1000, or no limit | now, sync through `SetVerticalSync` |
| Display | Interface size, text size | 50 to 200 % | now |
| Display | Frames in between | off, on. Shows the delay it adds | with slice N7 of neural picture |
| Display | Fullscreen | on, off | new: the client has no such option |
| Display | Language | as today | now |
| Sound | Master volume | 0 to 100 %, on top of the game's `MasterVolume` | now |
| Controls | the page of K3 | as today | now |
| Comfort | camera shake, camera motion, flashes | 0 to 100 %, 0 to 100 %, on or off. The engine applies them after the game's script, which cannot read them | with slice F3 of [game feel](camera-and-feel.md) |
| Devices | suits, trackers, hands, eyes | [device permissions](vr-and-devices.md#device-permissions) | that plan |
| Game | the game's rows, resume, quit (Studio: stop) | | now |

Editable mesh and image updates leave the menu: they are switches for finding faults and stay on the command line.

**A bad choice comes back.** A graphics change is kept once the picture has been shown for 10 seconds. A client that
ends before that starts with the value from before. If the menu's script fails, a fallback of three rows in C++ shows:
resume, reset graphics, quit.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| values | `PlayerSettings` in the host | a press in the menu | 0 | decides |
| what the renderer reads | `PlayerGraphics` in the game's world | the host | 0 while still | decides |
| rows | the menu's world | the host, on change | 0 while still | only shown |

Everything runs on the frame's own thread. The machine starts at the first Escape, or in the background if U1 says so,
and does not step while the menu is closed.

## Instruments

A span "engine menu" around its script step, layout and submit, and a counter of its draws, both in the F9 panel.
`just client-smoke` prints both once open and once closed. A refused `set` is logged with the row's name.

## Goes away

| old part | what | proof | in slice |
|---|---|---|---|
| K1 `SettingsMenu`, its drawing and its tests | delete | the new menu passes the same cases by name | E2 |
| K2 `DrawClientSettings` | delete. The Escape binding stays | P9 | E3 |
| drawing in K3 | delete | its test file passes on the logic alone | E5 |
| `DrawMenuPanel` | keep, for the three fallback rows | P6 | E5 |

## Slices

| id | what | done when | command | stop when |
|---|---|---|---|---|
| E1 | the wall: engine `Universe`, `Engine` origin, second pass, a menu with resume and quit behind a flag | P1: a hostile script and a hostile plugin, in both languages, try every way to list, find, message, clone and destroy, and reach 0 menu instances. P2: a package that asks for the capability is refused. P3: the three budgets hold | `just test-pr`, then `just client-smoke` | the pass cannot draw on top without changing the game's picture |
| E2 | the table, the file, Graphics, Display and Sound pages, the game's rows, mouse, keys, pad and touch | P4: each row survives a restart. P5: a damaged file gives start values and one log line. P6: a script error shows the fallback. P7: ray tracing changes in a running, joined game within 1 s, and the server's `RenderingProfile` is unchanged. P15: both frame names and every enum on `Lighting` are dropdowns in the Properties and Components panels. P14: with Off, a game's raster fallback is drawn, one that traces is refused, and without any the engine's is drawn: 0 rays in all three. P8: with a text box that takes focus back each frame, two presses open the menu | `just test-pr` | U4 breaks games and cannot be told in advance |
| E3 | Studio Play, one menu for each played panel | P9: two played clients have two menus, and one's Escape does not open the other's. A playtest plugin passes P1 | `just test-pr` | a panel cannot take its own Escape |
| E4 | quality levels, as scales the renderer applies to what the game asked for | P10: in the Forest demo Low takes at least 30 % less GPU time than High. P11: no world property changes | `just bench @big` | Low saves under 10 % |
| E5 | the Controls page in scripts | P12: the cases of `mono.client/tests/ControlsMenu.cpp` pass | `just test-pr` | none |
| E6 | the browser page | P13: open, change, reload, still changed, or U5 says why not | `just browser-check` | U5 finds nothing |

The [device page](vr-and-devices.md#permissions-slices) can start after E2. "Automatic" quality waits for the frame-budget
policy in the roadmap, and becomes one more choice of the Quality row.

The walk, on a joined Forest demo: Escape, Graphics, ray tracing to Performance, watch it change behind the menu, set
Low, Escape, walk on. Quit, start again, and it is still so. Then the same in Studio Play with two clients.

## Not doing

- A way for a game or a plugin to open the menu, add a page, or style it. The 12 rows of `SetMenuAction` stay.
- Moving the chat window up to this level. A game may turn chat off today, and that is meant.
- A menu in the server program.
- Player list, reports and friends: [session and social](session-and-social.md) can use this level later.
