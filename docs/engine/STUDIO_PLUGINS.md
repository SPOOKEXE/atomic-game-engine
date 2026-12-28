# Studio plugins

A Studio plugin is a folder under `ConfigRoot()/plugins/` with a `plugin.json`.
Examples are in `mono.studio/plugins/`. Copy one into the plugins folder to try it.

```
plugins/
  dock-panel/
    plugin.json          { "name": "Dock Panel", "main": "main.luau" }
    main.luau
  multi-file/
    plugin.json
    main.luau            require("./core/Counter")
    Status.server.luau   a second script, runs after main
    core/Counter.luau    require("../shared/Format")
    shared/Format.luau
```

## Manifest

| Key | Default | Meaning |
|---|---|---|
| `name` | required | The name in lists, and the `Plugin` instance's `Name`. |
| `id` | folder name | Stable identity for toolbar layout, enabled state and settings. |
| `main` | `main.luau` | The entry script, relative to the folder. A path that leaves the folder is refused. |
| `enabled` | `true` | Whether it runs. The Plugins menu overrides this per person. |
| `runs` | `studio` | `studio`, `playtest-server`, `playtest-client`, or `all`. |
| `memoryMegabytes` | `64` | The most memory the plugin's runtime may hold, from 1 to 1024. Game, server and client runtimes keep 64. |
| `description`, `version`, `author` | empty | Shown in the manager. |

## The instance tree

When a plugin loads, Studio mirrors its folder as instances:

```
PluginGuiService            not archivable: never saved, never in a Play snapshot
  Dock Panel  (Plugin)      the `plugin` global
    main      (Script)      the manifest's main is always a Script
    core      (Folder)
      Counter (ModuleScript)
  DockPanel   (DockWidgetPluginGui)
```

| On disk | Instance |
|---|---|
| folder | `Folder`, or the script its `init.luau` describes |
| `X.server.luau` | `Script` |
| `X.client.luau` | `LocalScript` |
| `X.luau`, `X.lua`, `X.js` | `ModuleScript` (`.server`/`.client` as above) |
| `X.model.json` | the Rojo model it describes, named `X` |
| `X.rbxm`, `X.rbxmx` | the one instance in that Roblox model, named `X` |
| `plugin.json`, dot files, other files | not mirrored |

All three plugin shapes become this tree: one script, a folder of instances
that includes scripts, or many scripts under one parent. `main` runs first,
then every other `Script` and `LocalScript` in tree order. All of them run in
one runtime for the plugin, with one module cache and one `plugin`.

The tree is local to the process that runs the plugin. In a playtest client,
whose world is a replica of the server's, the tree is built in the predicted
entity range, the only range a replica owns. Game instances in that world stay
under the server's authority.

World scripts never run anything under `PluginGuiService`. A game script that
asks for `PluginGuiService` is refused: it needs the `plugin-host` capability,
which only a plugin runtime has. `plugin` is nil in any script that is not a
plugin.

## require

`require` takes a `ModuleScript` or a path. A path follows Luau's
require-by-string rule over the instance tree, which is the same rule as over
the files:

| Path | Starts at |
|---|---|
| `./x`, `../x` | the requiring script's parent folder |
| `@self/x` | the requiring script itself (for `init.luau`, its folder) |

`.luau` and `.lua` on the last part are optional. A path that leaves the
`Plugin` instance is refused with a message naming the plugin.

Game scripts (`Script`, `LocalScript`, `ModuleScript`, Luau and JavaScript,
server and client) take the same paths over the game's tree. There `..` above
a service reaches the game, where a name is a service:
`require("../../ReplicatedStorage/Config")` from a script in a folder in
`Workspace`. A path above the game, or into `PluginGuiService`, is refused with
`leaves the game`. Each module
runs once per plugin runtime; `require("./a")` and `require(script.Parent.a)`
return the same value. A relative path starts at the module whose source holds
the `require` call, also when a function in that module runs later from a
script in another folder. A cycle raises with both names:
`require cycle: 'loop/y.luau' requires 'loop/x.luau'`.

Chunk names are the path relative to the plugin folder, so errors read
`core/Counter.luau:12`.

`scriptcheck` resolves the same paths, so `--!strict` types flow between a
plugin's modules, and refuses a require that leaves the plugin folder:

```
just scriptcheck plugins/multi-file
```

[SCRIPTCHECK.md](SCRIPTCHECK.md) covers checking a plugin kept in its own
repository, JSON output and the editor server.

## Time in edit mode

Studio does not tick a world that is being edited, so a plugin keeps its own
clock. `RunService.Heartbeat` fires once per Studio frame with the frame time.
`task.wait`, `task.delay`, a `WaitForChild` timeout and `Debris:AddItem` count
that frame time, not the world's tick: `task.wait(0.1)` resumes after about
0.1 seconds of Studio frames. A game script still counts world ticks.

`time()`, `elapsedTime()` and `DateTime.fromSimulated()` read the same plugin
clock, so they advance in edit mode. `tick()` still counts the world's ticks.

`os.time()`, `os.date()`, `DateTime.now()` and
`workspace:GetServerTimeNow()` read the machine's real time, sampled once per
Studio frame. Every call in one frame reads the same value. `os.clock()` reads
a monotonic high-resolution clock on every call, so two reads around a loop
time that loop. A plugin is not recorded, so it does not need the anchored
clock a game script reads. See [SCRIPT_TIME.md](SCRIPT_TIME.md).

A `ScreenGui` under `PluginGuiService` that no dock widget holds is an overlay
on the edit view. When several views show the world, the overlay lays out and
draws only in the view the pointer is over. `UserInputService:GetMouseLocation()`,
`workspace.CurrentCamera.ViewportSize` and `Camera:ViewportPointToRay` use that
view too. While the pointer is over no view of the world, the overlay stays in
the last view it was over, as Roblox Studio keeps plugin overlays in the active
view. Before the pointer has been over a view, the overlay is in the first open
view of the world.

`debug.profilebegin(label)` and `debug.profileend()` open and close a span in
the frame graph (Script category). A span still open when the current callback
returns or yields is closed there. `debug.traceback` and `debug.addlabel` are in
[SCRIPT_TRACEBACKS.md](SCRIPT_TRACEBACKS.md).

A Luau plugin can set breakpoints in game scripts and read what they recorded
through `BreakpointService`. See [BREAKPOINTS.md](BREAKPOINTS.md).

An `AnimationTrack` with `IsPlaying` set plays in a world that is not running,
as a preview: Studio advances playing tracks by the frame time and the
`Animator` poses the rig in the viewport. A running world advances its tracks
on its own tick.

The preview is not saved. Studio keeps the preview time apart from the world,
so `TimePosition` keeps the value the plugin set. The previewed pose goes only
to the viewport, including a world seen through a portal, and never to a
`Bone`. A save, an autosave, the copy that Play starts from and the undo
history all see the authored values, a preview does not mark the game as
modified, and a `Changed` listener on a `Bone` hears nothing from it. A plugin
that reads `TimePosition` or `Bone.Transform` reads its own value, not the
preview. A `Bone.Transform`
that a plugin writes itself, for example from `Heartbeat`, is authored and is
saved.

A `MeshPart` or `SkinnedMeshPart` whose `MeshId` is an `EditableMesh`'s
`ContentId` draws in the edit viewport. See
[SKINNED_EDITABLE_MESH.md](SKINNED_EDITABLE_MESH.md).

## Native code

A Luau plugin can run as native machine code. Put `--!native` on the first
line of a module to compile all of it, or put `@native` before one function.
Code without either runs as bytecode, and gives the same results.

Plugin modules compile at optimisation level 2 with type information, so
`--!strict` annotations such as `buffer`, `number` and `vector` make faster
native code. `vector.create`, `vector.dot`, `vector.cross` and
`vector.magnitude` are fast builtins in both backends.

The log line names the backend: `plugin 'Anatomy' started (native)`, or
`(interpreted)` on a machine where the native backend is not supported.
`scriptcheck --describe` reports the same as `pluginBackend`.

Game, server and client scripts always run as bytecode, because
`just determinism` and `just replay-check` compare runs byte for byte. See
[Faster scripts](../PROFILING.md#faster-scripts) for what helps those.

For bulk mesh work, `math.mesh`, `math.streams` and `math.deform` are faster
than either backend and work in game scripts too. See [MATH.md](MATH.md), which
also maps the old `MeshKernels`, `Triangle` and `GeometryService` calls.

## Hot reload

Studio polls each plugin folder. A change to any file under it, including a
required module, reloads that plugin. A change to `plugin.json` rescans every
plugin.

## The plugin object

`plugin` is the plugin's `Plugin` instance. These members follow Roblox:

| Member | Notes |
|---|---|
| `plugin:CreateToolbar(name, tab?)` | Returns a `PluginToolbar`. With `tab`, its buttons join that existing tab instead of a new one. See below. |
| `toolbar:CreateButton(id, tooltip, icon, text?)` | Returns a `PluginToolbarButton`. `Click`, `SetActive`, `Enabled`, `Icon`, `ClickableWhenViewportHidden`. |
| `plugin:CreatePluginAction(id, text, statusTip, icon?, allowBinding?)` | Listed in the Plugins menu. Choosing it fires `Triggered`. |
| `plugin:CreateDockWidgetPluginGui(id, info)` | `info` is `DockWidgetPluginGuiInfo.new(state, enabled, override, w, h, minW, minH)`. The widget has `Title`, `Enabled`, `WindowsMenuSection` and `BindToClose`. `Top` docks in the centre. Every widget is listed under Plugins > Plugin Widgets. |
| `widget:SetImageGraph(json)`, `widget:GetImageGraph()`, `widget.ImageGraphChanged` | Hosts the Image Composer node editor in the widget over an ImageGraph document. Each valid edit fires `ImageGraphChanged(json)`. `nil` removes the editor. See below. |
| `plugin:GetSetting(key)`, `plugin:SetSetting(key, value)` | Persisted per plugin id in `ConfigRoot()/plugin-settings/<id>.json`. Booleans, numbers, strings and tables of them. |
| `plugin:Activate(exclusiveMouse)`, `:Deactivate()`, `:IsActivated()`, `:IsActivatedWithExclusiveMouse()` | One plugin is active at a time. Activating another fires `Deactivation`. An exclusive mouse stops viewport selection. |
| `plugin:GetMouse()` | A `PluginMouse`: `X`, `Y`, `ViewSizeX`, `ViewSizeY`, `Hit`, `Origin`, `Target`, and `Button1Down`, `Button1Up`, `Move` while the plugin is active. |
| `plugin:GetSelectedRibbonTool()`, `plugin:SelectRibbonTool(tool)` | Studio's Select, Move, Rotate, Scale and None tools. |
| `plugin:OpenScript(script, lineNumber?)` | Opens a script tab, with the caret at the start of `lineNumber` when given. |
| `plugin:CreatePluginMenu(id, title?, icon?)` | Returns a `PluginMenu`: `AddAction(action)`, `AddNewAction(id, text, icon?)`, `AddMenu(menu)`, `AddSeparator()`, `Clear()`, `Title`, `Icon`. |
| `menu:ShowAsync()` | Shows the menu at the mouse and waits. Returns the chosen `PluginAction` and fires its `Triggered`, or returns nil when dismissed. Call it where the script can yield, such as a connection. |
| `plugin.GridSize` | The viewport grid step. |
| `plugin.Deactivation`, `plugin.Unloading` | `Unloading` fires before a reload or a switch-off. |

A plugin can read and set `Source` on a `Script`, `LocalScript` or
`ModuleScript`. It is the program text, as in Roblox. Setting it stores the
text in the world under a key named for its content and points the script at
it, so other scripts that ran the same file keep their text. A script that is
already running is not restarted; the new text runs the next time it starts.
A script tab open on it shows the new text, or, when it holds unsaved edits,
keeps them and offers Use New or Keep Mine.
A game script that reads or sets `Source` is refused: it needs the
`plugin-host` capability. In a playtest client a plugin can set `Source` only
on scripts it made itself, because the server owns the replicated ones.

`game:GetService("Selection")` is the selection service: `Get`, `Set`, `Add`,
`Remove`, and `SelectionChanged`, which fires on the plugin beat after the
selection changes.

The older flat calls still work on the same object with a dot:
`plugin.CreateToolbar(name)` returns a number, `plugin.CreateWidget(...)`,
`plugin.Label(...)` and the rest are unchanged. A colon call gets the Roblox
member and a dot call gets the flat call.

A JavaScript plugin (`"main": "main.js"`) gets the same object model with
dots: `plugin.CreateToolbar("x")`, `button.Click.Connect(f)`. JavaScript has
no colon, so where a flat call and a member share a name the member wins:
`plugin.CreateToolbar` returns a `PluginToolbar`, which the flat toolbar
calls also accept in place of an index. `menu.ShowAsync()` returns a promise.
`.js` files mirror like `.luau` ones, and `require` takes a `ModuleScript` or
a relative path; a module's value is what its file `return`s. Only scripts in
the main file's language run.

## Buttons in an existing tab, and the Windows menu

A toolbar can put its buttons into another plugin's tab instead of adding a
tab of its own. Name the tab as `<plugin id>/<toolbar id>`. Studio's own tabs
belong to Default Studio (`atomic.default-studio`): `transport` (the pinned
row), `home`, `model`, `script`, `view` and `plugins`.

```luau
local toolbar = plugin:CreateToolbar("Tags", "atomic.default-studio/view")
local button = toolbar:CreateButton("tags", "Show the tag editor", "", "Tags")

local widget = plugin:CreateDockWidgetPluginGui("Tags", DockWidgetPluginGuiInfo.new(Enum.InitialDockState.Right, false))
widget.Title = "Tags"
widget.WindowsMenuSection = "General"
button.Click:Connect(function()
	widget.Enabled = not widget.Enabled
end)
```

- The buttons come after the tab's own controls, on the tab's row of the same
  name (the first row unless the toolbar declares others).
- When the tab is not there, for example because its plugin is switched off,
  the toolbar gets a tab of its own named after it. A tab that itself joins
  another tab cannot be joined.
- The Toolbar Editor and the saved layout treat the buttons like any other.
- A malformed `tab` (no `/`, or an empty half) raises an error.

`widget.WindowsMenuSection` lists the widget in Studio's Windows menu as a
toggle under that section heading. `General`, `Script`, `Render` and `Engine`
add it to Studio's own sections. Any other name makes a new section after them.
An empty string, the default, leaves it out.

The Explorer and Properties panels are made the same way, by the built-in
native plugin `atomic.explorer-properties`. Its toolbar joins
`atomic.default-studio/view` and its two widgets use the `General` section.

## Image graph editor

A dock widget can host the node editor that Image Composer uses. The plugin
owns the document text; the editor is a view over it:

```lua
local widget = plugin:CreateDockWidgetPluginGui("Graph", DockWidgetPluginGuiInfo.new(Enum.InitialDockState.Float, true, false, 900, 500, 400, 300))
local graph = workspace:FindFirstChild("Skin") -- an ImageGraph
widget:SetImageGraph(graph:GetGraphDocument())
widget.ImageGraphChanged:Connect(function(json)
	graph:SetGraphDocument(json)
end)
```

The canvas edits nodes, sockets, links and every node property. The sidebar
has the node palette, the selected node's controls, output binding, output
formats and the 16-bit intermediates switch. `SetImageGraph` refuses a
document the graph reader refuses. An unconnected required input or another
invalid state shows its diagnostic under the canvas and fires nothing.
`GetImageGraph` returns the last valid document.

## Files and the clipboard

A plugin never names a path. A native dialog picks it, and the call waits for
the dialog: Luau yields, so call it where the script can yield, such as a
connection or `task.spawn`. JavaScript gets a promise. Each call is a `Plugin`
member (`plugin:SaveFile`) and a flat call (`plugin.SaveFile`) with the same
arguments. One dialog per plugin is open at a time.

| Call | Notes |
|---|---|
| `plugin:SaveFile(name, data, filters?)` | Suggests `name` and writes `data`, a string or a `buffer` (`Uint8Array` or `ArrayBuffer` in JavaScript). Returns the saved file name, or nil when cancelled. |
| `plugin:OpenFile(filters?, asText?)` | Returns `{ Name, Data }` for the chosen file, or nil when cancelled. `Data` is a `buffer` (`Uint8Array`), or a string when `asText` is true. |
| `plugin:SaveFolder(name, files)` | Asks for a parent folder and writes `files`, a table of relative paths to strings or buffers, into a new folder `name` inside it. Returns `name`, or nil when cancelled. |
| `plugin:ReadFile(path)` | Reads a file under the plugin's own folder and returns it as a `buffer` (`Uint8Array`), or nil when there is no such file. No dialog and no wait. The path must stay inside the folder, also through links, and the file is at most 64 MiB. Hot reload watches the folder, so a rebuilt data file reloads the plugin. |
| `plugin:SetClipboard(text)`, `plugin:GetClipboard()` | The system clipboard, as UTF-8 text. No dialog. |

`filters` is an array of `{ Name = "Images", Pattern = "png;jpg" }`. A pattern
lists extensions without dots, and `*` matches every file.

Limits:

- A file, or a folder's files in all, is at most 256 MiB.
- A `SaveFolder` path must stay inside the folder: no absolute paths and no
  `..` above it. `name` is one folder name with no separators.
- Clipboard text is at most 16 MiB.

```luau
button.Click:Connect(function()
	local saved = plugin:SaveFile("character.json", json, { { Name = "JSON", Pattern = "json" } })
	local opened = plugin:OpenFile({ { Pattern = "json" } }, true)
	if opened then print(opened.Name, #opened.Data) end
end)
```

## Text fields

`plugin.InputText(label, value, maxBytes?)` and
`plugin.InputTextMultiline(label, value, maxBytes?)` draw a text field inside a
widget's render function and return its text. A field holds at most
`maxBytes`, which defaults to and is capped at 64 KiB. A longer `value` is cut
on a UTF-8 character boundary.

## Undo

Studio's undo history records what plugin scripts change in the scene they
run against:

- Between `ChangeHistoryService:TryBeginRecording` and `FinishRecording`,
  every change to the scene is part of the recording. `Commit` makes it one
  undo step, `Append` adds it to the step before, and `Cancel` puts the scene
  back and records nothing.
- After a plugin calls `SetWaypoint`, changes outside a recording are recorded
  too, and each `SetWaypoint` makes the changes since the previous one into one
  step. Changes made before the first `SetWaypoint` of a plugin session are not
  recorded.
- Other changes outside a recording are not recorded.

Recorded: instances created and destroyed, `Parent`, writable saved
properties, attributes, `CollectionService` tags and saved script components.
Not recorded: anything that is not saved (a plugin's own instances, anything
not archivable, viewer-local instances), worlds that are running, and computed
properties such as `Position`, whose value `CFrame` carries. An undo of a
destroy rebuilds the subtree as it was when it was destroyed.

`ChangeHistoryService.OnUndo` and `OnRedo` fire with the step's name when
Studio's history moves. Undo and redo that restore tags do not fire
`CollectionService` signals.

## Plugins that ship with Studio

Studio also loads the plugins staged in `assets/plugins/` (`BundledPluginRoot()`,
found the same way as the example scenes). The build copies the folders that
`mono.studio/CMakeLists.txt` lists in `studio_bundled_plugins` from
`mono.studio/plugins/`. Bundled plugins load first, then installed ones. An
installed plugin with the same `id` as a bundled one replaces it, so a person
can install their own copy.

| Plugin | id |
|---|---|
| Collection Tags | `atomic.collection-tags` |

### Collection Tags

A dock panel for `CollectionService` tags, opened by its Tags toolbar button.

- The list shows every tag that has settings or carriers, grouped by `Group`,
  with a search box. `+` makes a tag from the search text.
- The box at the left of a row adds the tag to every selected instance, or
  removes it when all of them carry it. It shows `x` when all of the selection
  carries the tag and `-` when only some do.
- The colour square switches the tag's drawing in the viewport. The World switch
  switches all drawing.
- A tag whose name starts with `.` is hidden from the list and the tooltip. The
  Hidden switch shows hidden tags.
- The Tips switch shows a tooltip beside the pointer while it is over the edit
  view: the name and class of the instance under it, and that instance's tags
  in their colours and icons. The ray goes through parts with a transparency
  of 0.9 or more. An instance with no tags shows the tags of its parent
  `Model`. The tooltip hides while the pointer is over another panel.
- Right-clicking a tag opens a menu: Settings, Select All, Draw as, and Delete.
  Right-clicking a group opens a menu that switches the drawing of every tag in
  it or ungroups them. The square on a group row switches its drawing too.
- Clicking a name opens its settings: rename, group (with a button for each
  existing group), icon (one or two characters), draw type (Box, Outline,
  Sphere, Text, Icon, Highlight), depth testing, colour (hex, hue, saturation
  and value strips, presets), Select (every carrier), Delete, and the carriers
  by full name, up to 200. Clicking a carrier selects it. Selected carriers are bright.
- The switches are saved in plugin settings: `tooltip` and `showHidden`.

The settings are saved in the place, one `Configuration` per tag under
`ServerStorage/TagList` with the attributes `Color`, `Icon`, `Group`,
`DrawType`, `Visible` and `AlwaysOnTop`, which is the layout Roblox's Tag
Editor uses. The viewport drawing is adornments under the plugin's own
instance, which are not saved. The Highlight draw type puts one `Highlight` on
each carrier, which tints and outlines every part under it. With depth testing
off it uses `AlwaysOnTop`, otherwise `Occluded`. At most 31 highlights draw in
a world at once, as in Roblox.

Limits:

- A world holds at most 32 tag names. A full table reuses the slot of a name
  that nothing carries, and refuses a new name when every slot is held.
- Each edit runs inside a `ChangeHistoryService` recording, so Ctrl+Z
  reverses it as one step and Ctrl+Shift+Z puts it back.
- `GetInstanceAddedSignal`, `GetInstanceRemovedSignal`, `TagAdded` and
  `TagRemoved` fire for tag edits made on this machine. An undo that restores
  tags fires nothing; the panel compares its tag list once a second to catch
  those.

## Switching plugins on and off

The ribbon's Plugins tab has a Manage button, and the main menu has a Plugins
menu. Both list every bundled and installed plugin with a toggle. Switching one off
reloads plugins: its toolbars, widgets and actions go, and every script under
its `Plugin` instance stops with its runtime. Switching it on loads it again.
The state is saved in `ConfigRoot()/plugins.json`.
