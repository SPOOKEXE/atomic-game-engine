---
name: atomic-studio-plugins
description: Atomic Studio's editors, Studio plugins (toolbars, dock widgets, undo, selection) and driving Studio or the client from an agent through MCP, headless runs and AutomationService. Use when writing a plugin, finding an editor, or automating Studio or a game.
---

# Studio, plugins and agent control

Studio (`mono.studio`) is the editor. A plugin is a Luau or JavaScript folder that runs in its own
runtime. The `control` module serves the Model Context Protocol (MCP) from Studio, client and server.

## Editors (open from the Windows and Profilers menus)

| Editor | Edits or shows |
|---|---|
| Explorer, Properties, Worlds, Live Instances, History, Output, Components, Assets, CDN, Plugins | The scene, its scenes, undo history, log, content store and origins. |
| Scripts, Command Bar, Scripting | Script tabs with completion, one-off Luau, scripting settings. |
| Debugger, Breakpoints, Breakpoint History, Call Stack | Capture breakpoints: they record stack and locals and never pause. |
| UI Authoring | Style classes, themes, bindings, animation, localization arguments, accessibility of GUI. |
| Render Pipeline, Image Composer, Material Graph, Material Preview, Asset Pipeline | Node canvases for frame passes, image graphs, materials and asset bakes. |
| Procedural Generation | Forest and village generation. |
| Strand Editor, Biome Editor, Effect Timeline | Hair and fur strands, biomes, timed `Effect` events, also as a graph of effects that start effects. |
| Terrain, Foliage, Vegetation, Surface Masks, World Streaming | Brushes, plant species, masks and streaming cells. |
| Localization, Input Actions, Virtual Devices | String tables, the action map with live values, software controllers. |
| DataStore Config, DataStore Editor, Physics Settings | Stores, stored values, collision groups and contact feel. |
| Network, Bus, Changes, Team Create, Team Chat, Control (MCP) | Content traffic, cross-world messages, diff, shared editing, the MCP server. |
| Web Dashboard | Starts and stops the profilers as a page in a browser, as `--dashboard` does. |
| CPU and GPU Memory Graph | Who holds how much memory, by system. `precise breakdown` shows what is inside each. |
| CPU and GPU FrameGraph, CPU and GPU Heap, GPU Traffic, Statistics | Time and memory. |
| Updates | What was updated in each frame, by the place that did it, with the rows it looked at and how many were new. Finds work that is done again although nothing changed. |
| Script, Pipeline, Physics, Asset profilers, Content Processing | Where each subsystem's time goes. |
| Toolbar Editor, Dock Widgets (UI menu) | Studio's own layout. |

The View menu has viewport diagnostics (colliders, contacts, joints, LOD, impostors), flat and
isometric views, and the Device Emulator sits on each viewport. File imports Roblox places and
worlds. A Rojo project syncs with `--rojo PATH` and is never written.

## Writing a plugin

A folder under `ConfigRoot()/plugins/` with `plugin.json`: `name` (required), `id`, `main`
(`main.luau`), `enabled`, `runs` (`studio`, `playtest-server`, `playtest-client`, `all`),
`memoryMegabytes` (64, up to 1024). Copy from `mono.studio/plugins/`. A changed file reloads it.

| You want | Use | Facts |
|---|---|---|
| The plugin itself | global `plugin` (a `Plugin` under `PluginGuiService`) | Nil in game scripts. |
| Ribbon button | `plugin:CreateToolbar` gives `PluginToolbar`, `CreateButton` gives `PluginToolbarButton` | `tab` such as `atomic.default-studio/view` joins an existing tab. |
| Menu command | `plugin:CreatePluginAction` (`PluginAction.Triggered`), `plugin:CreatePluginMenu` (`PluginMenu:ShowAsync`) | |
| Docked panel | `plugin:CreateDockWidgetPluginGui(id, DockWidgetPluginGuiInfo.new(...))` | `DockWidgetPluginGui` is a `PluginGui`: put ordinary GUI in it (`atomic-ui`). `Title`, `Enabled`, `WindowsMenuSection`, `BindToClose`. |
| Node editor in a panel | `widget:SetImageGraph`, `ImageGraphChanged` | ImageGraph documents. |
| Viewport pointer | `plugin:Activate(exclusive)`, `plugin:GetMouse()` (`PluginMouse`: `Hit`, `Target`) | One plugin is active at a time. `plugin.GridSize`, `SelectRibbonTool`. |
| Selection | `game:GetService("Selection")` (type `SelectionService`): `Get`, `Set`, `Add`, `Remove`, `SelectionChanged` | |
| Undo | `ChangeHistoryService:TryBeginRecording`, `FinishRecording(id, Enum.FinishRecordingOperation)` | `Commit`, `Append` or `Cancel`. `SetWaypoint` also works. `OnUndo`, `OnRedo`. |
| Settings, files, clipboard | `GetSetting`, `SetSetting`, `OpenFile`, `SaveFile`, `SaveFolder`, `ReadFile`, `SetClipboard` | A plugin never names a path outside its folder. A dialog picks it and the call yields. |
| Script source | `Source` on scripts, `plugin:OpenScript(script, line)` | |

Time in edit mode: the world does not tick. `RunService.Heartbeat` and `task.wait` run on Studio
frames. Undo records only saved state: not computed properties such as `Position` (`CFrame` carries it).
A plugin that raises on many beats in a row is switched off with the reason kept.
`--!native` and `@native` compile to machine code. Check types with `just scriptcheck <folder>`.
More: [STUDIO_PLUGINS.md](../../docs/engine/STUDIO_PLUGINS.md).

## Driving the engine from an agent (MCP)

| You want | Do |
|---|---|
| Control Studio | `just mcp` (port 8738) and launch `.cache/build/dev/tools/mcpbridge --port 8738` as the stdio server (`mono.tools/mcpbridge`). `.mcp.json` already has it. |
| Control the client or server | `--mcp-port`; conventional ports: client 8736, server 8734, content origin 8732. |
| Run with no window | `--headless --frames N`. A data factory needs no frame budget. Studio: `--config-root DIR` keeps a run's settings apart. |
| A picture | `--capture PATH` writes a BMP, `--capture-world NAME` picks the scene; over MCP use the capture tools. |
| A data factory | `--data-factory --mcp-port PORT`: isolated, factory-owned worlds, deterministic steps, exports. [The data-factory command](../../.claude/commands/data-factory.md) has the workflow. |

The port is off unless asked for, binds 127.0.0.1, has no authentication and takes one client.
Nothing evaluates arbitrary script except `run_script_package` in a factory host.
Every tool is listed in [references/mcp-tools.md](references/mcp-tools.md).

## Playing the game from a script (`AutomationService`)

A client script drives mouse, keys, touch and gamepad through the real input path and looks up
what is on screen. Not for plugins or servers, which raise.

| You want | Use |
|---|---|
| Act | `Click`, `TapKey`, `HoldKey`, `TypeText`, `SetThumbstick`, `TouchDrag`, `ReleaseAll`. Each answers `true`, or `false` and a reason. |
| Look | `FindGui`, `GetInteractiveGui`, `GetVisibleParts`, `GetCharacterState`, `WorldToScreen`. It cannot read pixels. |
| Wait | `WaitForGui`, `WaitUntilIdle` |

F11 stops all scripted input; `--no-script-input` refuses it. Limits: 64 requests a tick, 256 queued.
Demo `Autoplay` plays a course this way. More: [AUTOMATION.md](../../docs/engine/AUTOMATION.md).

## Examples

- [tag-selection](examples/tag-selection/main.luau), with [plugin.json](examples/tag-selection/plugin.json): toolbar, menu action, dock widget, selection and one undo step. Copy the folder into the plugins folder.

## Read next

- `mono.studio/AGENTS.md`, `mono.engine/control/AGENTS.md`.
- [BREAKPOINTS.md](../../docs/engine/BREAKPOINTS.md), [VIRTUAL_DEVICES.md](../../docs/engine/VIRTUAL_DEVICES.md), [INPUT_ACTIONS.md](../../docs/engine/INPUT_ACTIONS.md).
