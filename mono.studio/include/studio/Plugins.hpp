#pragma once

// arch-waiver public-header: forward studio API. Plugin hosts consume this
// complete extension contract.

// Native C++ plugins and isolated script plugins hosted by Studio.
//
// Native definitions own editor adapters and may publish value-shaped bindings.
// Script plugins keep the engine's existing sandbox, step budget, memory ceiling,
// and one runtime per instance. Both contribute the same presentation records,
// so toolbar and widget composition does not care which language owns a tool.
// Binding scopes are move-only cleanup handles: closing one removes every Luau
// or JavaScript function the native plugin installed.
//
//     ~/Documents/atomic-game-engine/studio/plugins/
//       align-tool/
//         plugin.json     { "name": "Align", "main": "main.luau" }
//         main.luau
//         core/a.luau     require("./core/a") from main.luau
//
// A plugin's folder is mirrored as instances under a `Plugin` in the world's
// `PluginGuiService`, and `plugin` is that instance in Luau. `require` takes a
// `ModuleScript` or a path relative to the requiring script. See
// `BuildPluginInstances`, `ResolvePluginRequire` and
// `docs/engine/STUDIO_PLUGINS.md`.
//
// ## What a plugin can reach, and why it needs no new surface for it
//
// Everything a game script can: `Instance`, `workspace`, `game`, the datatypes,
// and - since v0.12 - `World`, the ECS underneath. That last one is what makes a
// tool possible without an editor API: a plugin declares a component, queries
// for entities carrying one, and writes values back, all through the same
// storage the editor is looking at.
//
// **The selection is a component, not a function call.** `studio.Selected` is a
// described component the editor puts on whatever is selected and takes off
// whatever is not, so a plugin reads it with `World:Query("studio.Selected")`
// and changes it with `entity:SetComponent("studio.Selected", {})`. The editor
// reads it back the same frame.
//
// That is deliberate rather than a shortcut around a missing API. A selection
// *is* per-entity state about the world, which is what a component is for - and
// putting it in the store means a plugin, a C++ system and the properties panel
// are three readers of one fact rather than three copies of it. `ecs/AGENTS.md`
// rule 2 is the argument, and it applies to the editor's own state as much as to
// a game's.
//
// ## What a plugin reaches of the editor
//
// Everything above is the *world*. The editor itself arrives through
// `script::HostSurface` - one seam, a value tree, no `lua_State` crossing a
// module boundary - as a `plugin` global:
//
//     local Selection = game:GetService("Selection")
//     local bar = plugin.CreateToolbar("My Tools")
//
//     plugin.CreateButton(bar, "Align", "Align the selection", function()
//         for _, part in Selection:Get() do
//             part.CFrame = CFrame.new(0, part.Position.Y, 0)
//         end
//     end)
//
//     local panel = plugin.CreateWidget("Align", true)
//     local root = plugin.GetWidgetGui(panel)
//     local button = Instance.new("TextButton")
//     button.Size = UDim2.fromScale(1, 1)
//     button.Text = "Clear selection"
//     button.Parent = root
//     plugin.SetWidgetRender(panel, function()
//         plugin.Label("Selected: " .. #Selection:Get())
//         if plugin.Button("Clear") then Selection:Set({}) end
//     end)
//
// | Group | Calls |
// |---|---|
// | the editor | `plugin.Notify`, `plugin.GetActiveWorld` |
// | the selection | `Selection:Get`, `:Set`, `:Add`, `:Remove` |
// | scripts in the scene | `plugin.GetScripts`, `.GetScriptSource`, `.SetScriptSource` |
// | toolbars | `plugin.CreateToolbar`, `.CreateToolbarTab`, `.CreateToolbarRow`,
// `.CreateToolbarColumn`, `.CreateButton`, `.CreateToggle`, `.CreateDropdown`,
// `.CreateLabel`, `.SetToolCell`, `.SetToolVisible`, `.SetToolWidth`,
// `.SetToolbarVisible`, `.SetToolbarPlacement` |
// | panels | `plugin.CreateWidget`, `.GetWidgetGui`, `.SetWidgetRender`, `.SetWidgetOpen`,
// `.SetWidgetDock`, `.SetWidgetSizeConstraints` |
// | viewport | `plugin.GetViewportOption`, `.SetViewportOption`, `.AddViewport` |
// | script editor | `plugin.OpenScript`, `.GetScriptSource`, `.SetScriptSource` |
// | inside a panel | `plugin.Label`, `.Button`, `.Checkbox`, `.Combo`, `.Separator`,
// `.InputText` |
//
// Viewport options use stable text names. `Grid`, `Particles`, `Direction
// Gizmo`, `3D Cursor`, `Orbit`, `Lock Direction`, and `Collider Outlines` are
// booleans. `Camera Speed`, `Grid Step` (`Grid Scale`), `Grid Major`, `Grid
// Reach` (`Grid Size`), `Grid Strength`, `Grid Alpha`, `Grid Axis Alpha`,
// `Grid Offset X`, and `Grid Offset Z` are numbers. `Grid Colour`, `Grid Axis X
// Colour`, and `Grid Axis Z Colour` take `RRGGBB` or `RRGGBBAA` text; `Color`
// spellings are accepted too.
//
// **`Selection` is a service and the rest is a table**, which is Roblox's own
// split rather than an inconsistency: a selection is a thing the editor *has*,
// so it is reached with `game:GetService` like every other service, and the
// plugin table is what this plugin is doing. A dotted host name is what builds
// it - `script/Host.hpp` - so `Selection:Get()`, `Selection.Get()` and
// `game:GetService("Selection")` are one object reached three ways.
//
// **`:Set`, `:Add` and `:Remove` take an array of `Instance`**, and the two ways
// that can go wrong get two different answers.
//
// **The argument being the wrong shape is refused.** Not a bare instance, not
// nil, not a table of named keys - each is a near-miss somebody types before
// reading anything, and accepting one would make their mistake read as "nothing
// happened". The refusal names what was given and, for the two common ones, what
// to write instead.
//
// **An item that is not selectable is skipped, with one warning per call.** A
// value of the wrong type is one case and an `Instance` that has been destroyed
// is the other, and the warning says which - the first means the plugin's code
// is wrong and the second means the world moved under it. Neither fails the
// call: a plugin selecting the results of a query it ran three frames ago should
// end up with the ones that are still there rather than an error it can do
// nothing about.
//
// The warning is capped at three named items with an exact count beside it,
// because a plugin passing a hundred stale handles is one mistake and should be
// one line.
//
// **`Selection:Set({})` deselects everything**, which is the whole of what an
// empty array means and needs no case of its own - as does a `Set` whose every
// item was skipped, which is the honest reading: the plugin asked for a
// selection of things that are not there. It is also why the binding
// reads an empty Luau table as an array rather than as a map - `{}` is one
// value and the reader has to pick, and this is the call that would otherwise
// have been refused.
//
// **`SelectionChanged` is not there.** A signal needs a connection list in the
// plugin's VM and a fan-out from the editor's frame, which the seam has no
// shape for yet; a plugin that has to react polls `Selection:Get()` on its
// heartbeat. Stated rather than left to be discovered.
//
// **Ids for editor objects, entities for world objects.** A `HostValue` has no
// userdata to hang a toolbar or dock window on, so their configuration calls
// take numeric handles. `GetWidgetGui` returns an entity because the retained
// collector is an ordinary world instance and the script already knows how to
// parent GUI instances to one.
//
// **The panel calls are only legal while a panel is drawing.** They are
// immediate-mode ImGui underneath, which is how every other panel in this editor
// works, so a `plugin.Label` from a heartbeat would draw into whatever window
// the editor happened to be building. The gate is set by the editor around the
// invoke rather than promised by the plugin.
//
// **Reading another script's source is not a hole in the sandbox.**
// `GetScriptSource` goes through `script::ReadSource` against this world's own
// `SourceCache`, so a name resolves to text the editor already holds and never
// to a file on disk. A plugin is a tool running on a project somebody opened; it
// reads what its user is already looking at.
//
// ## One runtime per script instance, and one failure each
//
// **Every script plugin gets its own `script::Runtime`.** Two plugins sharing one would
// share a global table, a step budget and a memory ceiling, so a plugin that
// looped would stop the others and a plugin that set a global would be read by
// them. The cost is a VM per plugin, which is the same trade the engine already
// makes per world.
//
// **A plugin that fails is switched off and named.** It does not stop the load,
// it does not stop the beat, and the reason is kept where somebody can read it -
// the same rule the universe sync follows one file over, for the same reason: an
// author with five plugins and one mistake has to be told which.
//
// @tier client

#include <engine/assets/Texture.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Input.hpp>
#include <engine/script/ComputeBridgeFwd.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/Language.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct SDL_Window;

namespace engine::script {
	class Runtime;
}

namespace studio {
	struct PluginImageGraphEditor;
}

namespace studio {
	class Editor;

	// One place a plugin may run while it is hosted by Studio.
	//
	// @since v0.21
	enum class PluginRunTarget : uint8_t {
		Studio = 1u << 0,
		PlaytestServer = 1u << 1,
		PlaytestClient = 1u << 2,
	};

	// Bit mask of editor contexts in which a plugin may run.
	using PluginRunTargets = uint8_t;

	// Target mask helpers and stable manifest text.
	// @since v0.21
	//@{
	constexpr PluginRunTargets PluginTarget(PluginRunTarget target) {
		return static_cast<PluginRunTargets>(target);
	}

	constexpr bool RunsIn(PluginRunTargets targets, PluginRunTarget target) {
		return (targets & PluginTarget(target)) != 0;
	}

	const char *Describe(PluginRunTarget target);
	std::optional<PluginRunTarget> ParsePluginRunTarget(std::string_view text);
	//@}

	// The component the editor's selection is published as.
	//
	// **A tag - no fields - because the fact is binary.** Whether an instance is
	// selected is the whole of it; anything else about the selection is a
	// property of the *editor*, not of the instance, and belongs where the rest
	// of the editor's state does.
	//
	// @since v0.12
	inline constexpr std::string_view SELECTED_COMPONENT = "studio.Selected";

	// Registers `studio.Selected`, so a plugin can name it before anything is
	// selected.
	//
	// **Idempotent, and called when the editor starts rather than when the first
	// thing is selected.** A component registered mid-session takes an id
	// decided by how long somebody browsed before clicking, and `ecs::Components`
	// exists to stop exactly that.
	//
	// @return `true` when the component is registered and usable.
	// @since v0.12
	bool RegisterSelectionComponent();

	// The immediate-mode control represented by one toolbar item.
	//
	// @since v0.20
	enum class PluginControlKind : uint8_t {
		Button,
		Toggle,
		Dropdown,
		Label,
		Builtin,
	};

	// Where a toolbar is composed in Studio's top strip.
	// @since v0.20
	enum class PluginToolbarPlacement : uint8_t {
		Tabbed,
		Pinned,
	};

	// Stable text for script/config input.
	// @since v0.20
	//@{
	const char *Describe(PluginToolbarPlacement placement);
	std::optional<PluginToolbarPlacement> ParsePluginToolbarPlacement(std::string_view text);
	//@}

	// One native control group contributed by the Default Studio plugin.
	//
	// Keeping these as data is what lets the toolbar editor move and hide the
	// built-in controls through the same path as an installed plugin's controls.
	//
	// @since v0.20
	enum class BuiltinStudioTool : uint8_t {
		None,
		Play,
		PlayHere,
		Run,
		Pause,
		Stop,
		SpawnPlayer,
		RemovePlayer,
		PlayerCount,
		ViewportName,
		SceneSelector,
		WorldState,
		InsertObject,
		SelectMode,
		MoveMode,
		RotateMode,
		ScaleMode,
		SnapToggle,
		SnapDistance,
		SnapDegrees,
		ScaleFaces,
		Anchor,
		Lock,
		Align,
		Facing,
		Wireframe,
		EditPivot,
		ResetPivot,
		PivotNotice,
		Duplicate,
		Delete,
		Deselect,
		Undo,
		Redo,
		SelectionCount,
		CreateScript,
		CreateLocalScript,
		CreateModuleScript,
		ScriptDestination,
		ScriptEditorPanel,
		DebuggerPanel,
		CommandBarPanel,
		Grid,
		Particles,
		ViewportIndicator,
		Cursor3D,
		OrbitAroundCursor,
		DirectionLock,
		OutputPanel,
		AssetsPanel,
		StatisticsPanel,
		DatasetEditorPanel,
		CameraSpeed,
		PluginReload,
		PluginManage,
		ToolbarEditor,
		DockWidgetEditor,
		PluginStatus,
	};

	// A CPU copy of one renderer texture used while a CanvasGroup is rasterised.
	//
	// The handle alone is insufficient because renderer handles can be recycled.
	// The renderer revision and asset name make a retained source valid only for
	// the resource state that supplied it.
	struct PluginGroupImageSource {
		// Asset that produced the renderer texture.
		engine::core::Name Asset;
		// CPU texture data retained for group rasterisation.
		engine::assets::TextureData Image;
	};

	// Per-widget CPU sources for CanvasGroup rasterisation. The caller supplies
	// the renderer revision and a total-cache budget so this cache never makes
	// texture readback a per-frame cost or grow without a bound.
	class PluginGroupImageCache {
	  public:
		// Maximum CPU texture bytes retained by this cache.
		static constexpr size_t MAXIMUM_BYTES = 16u * 1024u * 1024u;

		// Starts a renderer revision, discarding stale texture sources.
		void BeginRevision(uint64_t revision) {
			if (Revision != revision) {
				Sources.clear();
				Unavailable.clear();
				Bytes = 0;
				Revision = revision;
			}
		}

		// Reports whether this texture requires a CPU copy for the revision.
		[[nodiscard]] bool NeedsCopy(uint64_t revision, uintptr_t texture, engine::core::Name asset) const {
			if (Revision != revision) {
				return true;
			}
			const auto found = Sources.find(texture);
			if (found != Sources.end() && found->second.Asset == asset) {
				return false;
			}
			const auto unavailable = Unavailable.find(texture);
			return unavailable == Unavailable.end() || unavailable->second != asset;
		}

		// Retains a valid CPU texture when both cache budgets permit it.
		[[nodiscard]] bool Store(
			uintptr_t texture,
			engine::core::Name asset,
			engine::assets::TextureData image,
			size_t totalRemaining
		) {
			if (!image.IsValid() || Sources.contains(texture)) {
				return false;
			}
			const size_t allowed = std::min(MAXIMUM_BYTES - Bytes, totalRemaining);
			if (image.Pixels.size() > allowed) {
				return false;
			}
			Bytes += image.Pixels.size();
			Unavailable.erase(texture);
			Sources.emplace(texture, PluginGroupImageSource{asset, std::move(image)});
			return true;
		}

		// Records that a texture could not provide a CPU copy this revision.
		void MarkUnavailable(uintptr_t texture, engine::core::Name asset) {
			Unavailable.insert_or_assign(texture, asset);
		}

		// Removes one texture source and returns its released byte count.
		[[nodiscard]] size_t Remove(uintptr_t texture) {
			const auto found = Sources.find(texture);
			Unavailable.erase(texture);
			if (found == Sources.end()) {
				return 0;
			}
			const size_t released = found->second.Image.Pixels.size();
			Sources.erase(found);
			Bytes -= released;
			return released;
		}

		// Returns a retained CPU texture source, if present.
		[[nodiscard]] const engine::assets::TextureData *Find(uintptr_t texture) const {
			const auto found = Sources.find(texture);
			return found == Sources.end() ? nullptr : &found->second.Image;
		}

		// Clears all retained sources and returns their released byte count.
		[[nodiscard]] size_t Clear() {
			const size_t released = Bytes;
			Sources.clear();
			Unavailable.clear();
			Bytes = 0;
			return released;
		}

		// Returns current retained CPU texture bytes.
		[[nodiscard]] size_t Size() const {
			return Bytes;
		}

	  private:
		uint64_t Revision = 0;
		size_t Bytes = 0;
		std::unordered_map<uintptr_t, PluginGroupImageSource> Sources;
		std::unordered_map<uintptr_t, engine::core::Name> Unavailable;
	};

	// One native panel declared by an engine-owned native plugin: Default
	// Studio, or Explorer/Properties for those two.
	//
	// The declaration belongs to the plugin layer, while the body remains the
	// native adapter that already owns its ECS and editor interactions.
	//
	// @since v0.21
	enum class BuiltinStudioPanel : uint8_t {
		None,
		Explorer,
		Properties,
		ComponentInspector,
		DatasetEditor,
		RobloxImport,
	};

	// Where a plugin asks its dock widget to appear on first use.
	//
	// The person's saved ImGui layout wins after first use.
	//
	// @since v0.20
	enum class PluginDock : uint8_t {
		Floating,
		Centre,
		Left,
		Right,
		Bottom,
	};

	// Stable text for a dock target and its parser for script/config input.
	// @since v0.20
	//@{
	const char *Describe(PluginDock dock);
	std::optional<PluginDock> ParsePluginDock(std::string_view text);
	//@}

	// The memory a plugin runtime gets without `"memoryMegabytes"`, and the
	// most it may ask for.
	inline constexpr size_t PLUGIN_MEMORY_DEFAULT_MEGABYTES = 64u;
	inline constexpr size_t PLUGIN_MEMORY_MAX_MEGABYTES = 1024u;

	// What a `plugin.json` says.
	//
	// @since v0.12
	struct PluginManifest {
		// What it calls itself, for a list and a log line.
		std::string Name;

		// One sentence, shown beside the name.
		std::string Description;

		// The entry script, relative to the plugin's own folder.
		//
		// **Relative and refused if it escapes**, which is the one piece of
		// path handling here that is a decision rather than plumbing: a `main`
		// of `../../../../etc/passwd` is a plugin reading a file outside its
		// folder, and a manifest is a file somebody downloaded.
		std::string Main = "main.luau";

		// Whether the editor should run it. A plugin somebody switched off stays
		// on disk and stays listed.
		bool Enabled = true;

		// Stable identity used by toolbar and manager preferences. Empty in a
		// manifest means the plugin folder name is used during discovery.
		std::string Id;

		// Optional manager metadata.
		//@{
		std::string Version;
		std::string Author;
		//@}

		// The Studio-owned contexts that receive an instance. Old manifests run
		// only while authoring, which preserves their existing behaviour.
		PluginRunTargets Runs = PluginTarget(PluginRunTarget::Studio);

		// The most memory the plugin's runtime may hold, from
		// `"memoryMegabytes"`. Plugins are editor tools somebody installed, so
		// they may ask for more than a game runtime gets, up to
		// `PLUGIN_MEMORY_MAX_MEGABYTES`.
		size_t MemoryMegabytes = PLUGIN_MEMORY_DEFAULT_MEGABYTES;
	};

	// A toolbar a plugin asked for, and the buttons on it.
	//
	// **Flat ids rather than objects, because the seam carries values.** A
	// `HostValue` has no userdata tag to hang a toolbar on, so a plugin holds
	// the number it was given and passes it back - which is the same shape every
	// immediate-mode API in this editor already has.
	//
	// @since v0.12
	struct PluginButton {
		// What the plugin called it, and what the button says.
		std::string Name;

		// The line under the cursor when somebody hovers it.
		std::string Tooltip;

		// What to call when it is pressed, in the plugin's own VM.
		engine::script::HostCallback OnClick;

		// Native C++ plugins use value arguments too, keeping toolbar dispatch
		// independent of either scripting VM.
		std::function<void(engine::script::HostArguments)> NativeOnClick;

		// Whether it draws as held. A plugin sets this to show a mode.
		bool Active = false;

		// Stable within its toolbar. Generated from creation order when the
		// plugin does not provide one.
		std::string Id;

		// What this item draws. `Builtin` is reserved for Default Studio.
		PluginControlKind Kind = PluginControlKind::Button;

		// Dropdown choices and the selected zero-based row.
		//@{
		std::vector<std::string> Options;
		size_t Selected = 0;
		//@}

		// Toggle and dropdown changes use this callback. A button uses `OnClick`.
		engine::script::HostCallback OnChanged;
		// Native callback for a toggle or dropdown change.
		std::function<void(engine::script::HostArguments)> NativeOnChanged;

		// The plugin's defaults. A person's toolbar layout may override both.
		//@{
		bool Visible = true;
		float Width = 92.0f;
		//@}

		// Native control group when `Kind` is `Builtin`.
		BuiltinStudioTool Builtin = BuiltinStudioTool::None;

		// The `PluginToolbarButton` a `toolbar:CreateButton` made, whose
		// `Click` event a press fires. Null for a flat `plugin.CreateButton`.
		engine::ecs::Entity Instance;

		// Roblox's button state, written through the instance's members.
		// A disabled button draws greyed out and cannot be pressed.
		//@{
		bool Enabled = true;
		std::string Icon;
		bool ClickableWhenViewportHidden = false;
		//@}

		// Stable grid cell names. Empty means automatic placement in declaration
		// order, which preserves every pre-grid plugin.
		//@{
		std::string Row;
		std::string Column;
		//@}

		// Item keys a person's toolbar layout may hold for this control from
		// before it moved to this plugin or toolbar. When the control's own key
		// has no saved preference, the first of these that has one applies.
		std::vector<std::string> FormerKeys;
	};

	// One named row or column in a plugin toolbar grid.
	// @since v0.20
	struct PluginToolbarTrack {
		// Stable row or column identity.
		std::string Id;

		// Optional control width for a declared column. Zero keeps each control's
		// own width. Rows do not use this field.
		float Width = 0.0f;
	};

	// @since v0.12
	struct PluginToolbar {
		// The section's title.
		std::string Name;

		// Its buttons, in the order they were created.
		std::vector<PluginButton> Buttons;

		// Stable within the plugin. Generated from creation order when omitted.
		std::string Id;

		// Whether this tab is offered by default.
		bool Visible = true;

		// Pinned toolbars share the permanent first row. Tabbed toolbars appear in
		// the selectable ribbon below it.
		PluginToolbarPlacement Placement = PluginToolbarPlacement::Tabbed;

		// Another toolbar whose tab or pinned row these controls join, written
		// `<plugin id>/<toolbar id>`, such as `atomic.default-studio/view`.
		// Empty gives the toolbar a tab of its own, as does a target that no
		// running plugin declares or that itself joins another toolbar.
		// Controls append after the target's own columns. See `PluginTabKey`.
		std::string Tab;

		// Stable grid declarations. Empty vectors produce an implicit row and one
		// automatic column per control.
		//@{
		std::vector<PluginToolbarTrack> Rows;
		std::vector<PluginToolbarTrack> Columns;
		//@}

		// The `PluginToolbar` a `plugin:CreateToolbar` made, or null.
		engine::ecs::Entity Instance;
	};

	// A docked panel a plugin asked for.
	//
	// The dock is ImGui-owned, while its content may use either plugin immediate
	// calls or the engine's retained GUI tree. `Gui` is the collector at that
	// seam; the compiled list and router stay here because they are host state,
	// not replicated world facts.
	//
	// @since v0.12
	struct PluginWidget {
		// The visible window title. Its ImGui identity also includes the plugin
		// and widget ids, so two plugins may use the same title.
		std::string Title;

		// Whether the window is open. A plugin may set it and a person may close
		// it, and both write here.
		bool Open = false;

		// What to call while it is open, in the plugin's own VM.
		engine::script::HostCallback Render;

		// Immediate-mode render callback for a native C++ plugin widget.
		std::function<void()> NativeRender;

		// An image graph node editor drawn into the widget, when the plugin hosts one.
		// Shared so this header needs only the declaration.
		std::shared_ptr<PluginImageGraphEditor> ImageGraph;

		// Native dispatch for widgets contributed by the engine-owned native
		// plugins. Installed plugins leave this as `None` and render through
		// their VM callback.
		BuiltinStudioPanel BuiltinPanel = BuiltinStudioPanel::None;

		// The last open state shared with the native panel flag, or with a
		// script widget's `Enabled`. This resolves changes from either side,
		// including menus, toolbar actions and window closes, without making two
		// independent owners of the setting.
		bool SynchronizedOpen = false;

		// The retained content root created with this dock widget, plus the host
		// caches that turn it into pixels and pointer events.
		//@{
		engine::ecs::Entity Gui;
		engine::gui::Compiled GuiList;
		engine::gui::Router GuiRouter;
		//@}

		// Sources retained only for CanvasGroup rasterisation. They are invalidated
		// when the renderer changes a resource and released when grouping stops.
		PluginGroupImageCache GroupImages;

		// What the plugin coloured it, if anything. See `SetWidgetColour`.
		//
		// **The plugin's, not the person's.** Every other panel in the editor
		// takes its colours from the settings page, because they are the
		// editor's panels and the person owns them; this one was created by a
		// script and the script owns it. A settings page that listed a plugin's
		// widgets would be a page whose rows appear and vanish as plugins load,
		// and whose entries outlive the plugin that made them.
		//
		// Resolved over the editor's theme rather than instead of it, so a
		// widget that sets one colour keeps every other colour in step with the
		// palette around it - see `engine::ui::ScopedColours`.
		//
		// @since v0.13
		// Defaulted rather than left to the aggregate, so a `PluginWidget`
		// built by naming the members before it does not warn under the `ci`
		// preset. An empty override set is "take the editor's theme", which is
		// what those sites mean.
		engine::ui::ThemeColours Colours = {};

		// Stable within the plugin and the first-use docking request.
		//@{
		std::string Id;
		PluginDock Dock = PluginDock::Floating;
		//@}

		// `widget:BindToClose(f)`. When set, closing the window calls this
		// instead, and the plugin decides whether to set `Enabled` false.
		engine::script::HostCallback OnClose;

		// Window constraints in scaled pixels. A zero maximum means unbounded.
		//@{
		float MinimumWidth = 160.0f;
		float MinimumHeight = 100.0f;
		float MaximumWidth = 0.0f;
		float MaximumHeight = 0.0f;
		//@}

		// The Windows menu section that lists this widget as an open toggle,
		// such as `General` or a new name of the plugin's own. Empty leaves it
		// out of the Windows menu; Plugins > Plugin Widgets lists it either way.
		std::string WindowsMenuSection;
	};

	// Presentation shared by native and script plugins. Runtime ownership stays
	// in the two distinct loaded records below.
	//
	// @since v0.21
	struct PluginPresentation {
		// Its folder, which is also its identity: two plugins may call
		// themselves the same thing and they are still two plugins.
		std::filesystem::path Root;

		// What its manifest said.
		PluginManifest Manifest;

		// Whether it is running. False for one that was switched off, and for
		// one that failed.
		bool Running = false;

		// Why it is not, in the words somebody can act on. Empty when it is.
		std::string Error;

		// Whether discovery accepted the manifest and identity. Source reloads may
		// retry runtime failures, but only a manifest rescan may clear this gate.
		bool DefinitionValid = true;

		// What it asked the editor for.
		//@{
		std::vector<PluginToolbar> Toolbars;
		std::vector<PluginWidget> Widgets;
		//@}

		// Default Studio uses compatibility keys for toolbar preferences written
		// before each built-in control gained its own stable id.
		bool Builtin = false;

		// Native presentations are owned by `LoadedCppPlugin`; the rest by a
		// `LoadedPlugin` script instance.
		bool Native = false;
	};

	class PluginBindingRegistry;

	// A `plugin:CreatePluginAction`. Studio lists every action under the
	// Plugins menu, and choosing one fires its instance's `Triggered`.
	//
	// @since v0.26
	struct PluginActionRecord {
		engine::ecs::Entity Instance;
		std::string Id;
		std::string Text;
		std::string StatusTip;
		std::string Icon;
		bool AllowBinding = true;
		// False for one `PluginMenu:AddNewAction` made, which only its menu shows.
		bool Listed = true;
	};

	// A `plugin:CreatePluginMenu`: rows of actions, submenus and separators,
	// shown at the mouse by `PluginMenu:ShowAsync`.
	//
	// @since v0.26
	struct PluginMenuRecord {
		// One row. A null `Target` is a separator.
		struct Row {
			engine::ecs::Entity Target;
			bool Submenu = false;
		};

		engine::ecs::Entity Instance;
		std::string Id;
		std::string Title;
		std::string Icon;
		std::vector<Row> Rows;
	};

	// Owns a plugin's instance subtree: its `Plugin` under `PluginGuiService`
	// and everything mirrored from its folder. Destroying or resetting the
	// handle destroys the subtree; moving it hands the subtree over.
	//
	// The store must outlive the handle, which is the same promise a plugin's
	// surface already makes.
	//
	// @since v0.26
	class PluginInstanceTree {
	  public:
		PluginInstanceTree() = default;
		PluginInstanceTree(engine::ecs::Store &store, engine::ecs::Entity root) : World(&store), Root(root) {}
		~PluginInstanceTree();
		PluginInstanceTree(const PluginInstanceTree &) = delete;
		PluginInstanceTree &operator=(const PluginInstanceTree &) = delete;
		PluginInstanceTree(PluginInstanceTree &&other) noexcept;
		PluginInstanceTree &operator=(PluginInstanceTree &&other) noexcept;

		// Destroys the subtree now, if it is still alive.
		void Reset();

		// Lets go of the subtree without touching the world. For a playtest
		// world, which Stop discards whole and which may already be gone.
		void Forget() {
			World = nullptr;
			Root = engine::ecs::NULL_ENTITY;
		}

		// The `Plugin` instance, or null.
		engine::ecs::Entity Instance() const {
			return Root;
		}

	  private:
		engine::ecs::Store *World = nullptr;
		engine::ecs::Entity Root;
	};

	// One choice a file dialog offers: a label and `;`-separated extensions
	// without dots, such as `png;jpg`. `*` matches every file.
	//
	// @since v0.26.1
	struct PluginFileFilter {
		std::string Name;
		std::string Pattern;
	};

	// The native dialogs and clipboard behind `plugin.SaveFile`, `OpenFile`,
	// `SaveFolder`, `SetClipboard` and `GetClipboard`.
	//
	// The dialog picks the path, so a plugin never names one. `Editor` holds the
	// SDL one; tests swap in a fake that answers without a window.
	//
	// @since v0.26.1
	class PluginNative {
	  public:
		// Called once with the chosen path, or with nothing when cancelled. May
		// run on another thread.
		using Answer = std::function<void(std::optional<std::string>)>;

		virtual ~PluginNative() = default;

		// Asks where to save a file, suggesting `name`.
		virtual void
		SaveFile(std::string_view name, std::vector<PluginFileFilter> filters, Answer answer) = 0;

		// Asks for one existing file.
		virtual void OpenFile(std::vector<PluginFileFilter> filters, Answer answer) = 0;

		// Asks for a folder to save into.
		virtual void OpenFolder(Answer answer) = 0;

		// The system clipboard as UTF-8 text.
		//@{
		virtual bool SetClipboard(const std::string &text) = 0;
		virtual std::string GetClipboard() = 0;
		//@}
	};

	// The SDL dialogs and clipboard, parented to `*window` when it is set.
	//
	// @param window Where the editor keeps its window, read at each call.
	std::unique_ptr<PluginNative> MakeSdlPluginNative(SDL_Window *const *window);

	// Dialog answers waiting for the plugin beat, keyed by the suspended
	// call's token. Shared with the `PluginNative::Answer`s in flight, which
	// may outlive a plugin or run on another thread.
	//
	// @since v0.26.1
	struct PluginDialogAnswers {
		std::mutex Lock;
		std::vector<std::pair<uint64_t, std::optional<std::string>>> Ready;
	};

	// The most a plugin may read or write through one file call, and the most
	// `InputText` holds. Stated in `docs/engine/STUDIO_PLUGINS.md`.
	//
	// @since v0.26.1
	//@{
	inline constexpr size_t PLUGIN_FILE_MAX_BYTES = 256u * 1024u * 1024u;
	// The largest file `plugin:ReadFile` reads from the plugin's own folder.
	inline constexpr size_t PLUGIN_DATA_FILE_MAX_BYTES = 64u * 1024u * 1024u;
	inline constexpr size_t PLUGIN_INPUT_MAX_BYTES = 64u * 1024u;
	inline constexpr size_t PLUGIN_CLIPBOARD_MAX_BYTES = 16u * 1024u * 1024u;
	//@}

	// One script plugin instance. A definition may have one instance per
	// matching Studio, playtest-server, or playtest-client world.
	//
	// @since v0.21
	struct LoadedPlugin : PluginPresentation {
		// Its own VM, or null when it could not be started.
		std::shared_ptr<engine::script::Runtime> Vm;

		// How many times its heartbeat has raised. A plugin that throws every
		// frame is switched off rather than logged sixty times a second.
		size_t Faults = 0;

		// Whether it came from `BundledPluginRoot` rather than `PluginRoot`.
		bool Bundled = false;

		// The bundled folder an installed plugin with the same identity
		// replaced, or empty. Hot reload watches it so its presence on disk is
		// not read as a new plugin.
		std::filesystem::path Shadows;

		// The context this instance belongs to.
		//@{
		PluginRunTarget Target = PluginRunTarget::Studio;
		engine::world::WorldId World;
		PluginBindingRegistry *Bindings = nullptr;
		engine::script::Language Language = engine::script::Language::Luau;
		//@}

		// What it asked to hear about from `ChangeHistoryService`.
		//
		// **One slot per event rather than a list**, because a list would need
		// a disconnect to go with it and the seam has no handle to disconnect
		// by. Registering twice replaces, which is the behaviour a plugin that
		// re-registers on reload actually wants.
		//
		// @since v0.13
		//@{
		engine::script::HostCallback OnUndo;
		engine::script::HostCallback OnRedo;
		engine::script::HostCallback OnRecordingStarted;
		engine::script::HostCallback OnRecordingFinished;
		//@}

		// A history call this plugin made while the editor was busy.
		struct PendingHistoryCall {
			// What the suspended caller resumes on.
			uint64_t Token = 0;
			// The `ChangeHistoryService` member, without the service prefix.
			std::string Method;
			// What it was passed.
			std::vector<engine::script::HostValue> Arguments;
		};

		// `ChangeHistoryService` calls that replay or rewrite history, made from
		// inside an editor callback and waiting for the editor's next safe point.
		// See `Editor::RunPendingPluginHistory`. Cleared whenever the VM is, so
		// a restarted plugin never runs a call its previous run made.
		std::vector<PendingHistoryCall> PendingHistory;

		// Its half of the seam, kept alive as long as its runtime is.
		//
		// **A `unique_ptr` because `HostSurface` is not copyable and the plugin
		// list is**, and because the runtime holds a raw pointer to it - so it
		// has to sit still while the vector it lives beside grows.
		std::unique_ptr<engine::script::HostSurface> Surface;

		// The `Plugin` instance and its mirrored folder. Declared after
		// `Surface` so it is destroyed first; `UnloadPlugins` fires
		// `Unloading` before either goes.
		//
		// @since v0.26
		PluginInstanceTree Tree;

		// Every mirrored script instance and the file it came from, relative
		// to `Root` with `/` separators. Chunk names and `require` errors use
		// these paths.
		std::unordered_map<uint64_t, std::string> Files;

		// What `plugin:CreatePluginAction` made, in creation order.
		std::vector<PluginActionRecord> Actions;

		// What `plugin:CreatePluginMenu` made, in creation order.
		std::vector<PluginMenuRecord> Menus;

		// The menu `PluginMenu:ShowAsync` is showing, and the caller waiting on
		// it. `Token` is zero when nothing is shown.
		struct ShownMenu {
			uint64_t Token = 0;
			engine::ecs::Entity Menu;
			// Whether the popup has been opened, so a closed one reads as dismissed.
			bool Opened = false;
			// Whether it closed, and the action chosen (null when dismissed).
			bool Closed = false;
			engine::ecs::Entity Chosen;
		};
		ShownMenu Showing;

		// The file call waiting on a native dialog. `Token` is zero when none
		// is. `Editor::ResolvePluginFiles` does the reading or writing once the
		// dialog answers.
		//
		// @since v0.26.1
		struct FileRequest {
			enum class Kind : uint8_t { Save, Open, Folder };
			uint64_t Token = 0;
			Kind Call = Kind::Save;
			// What `SaveFile` writes.
			std::string Bytes;
			// What `SaveFolder` writes: the folder's name and each relative
			// path with its bytes.
			std::string Folder;
			std::vector<std::pair<std::string, std::string>> Files;
			// Whether `OpenFile` answers a string rather than a buffer.
			bool AsText = false;
		};
		FileRequest Filing;

		// `Selection.SelectionChanged`'s one dispatcher; see `IsHostSignal`.
		engine::script::HostCallback OnSelectionChanged;

		// The `PluginMouse` `plugin:GetMouse` returns, made on first use.
		engine::ecs::Entity Mouse;

		// `plugin:Activate`. Studio keeps at most one plugin active; activating
		// another fires this one's `Deactivation`.
		//@{
		bool Activated = false;
		bool ExclusiveMouse = false;
		//@}
	};

	// Fires `Unloading` on every running plugin, then destroys them.
	//
	// The one way a plugin list is emptied, so a plugin always hears it is
	// going while its VM, surface and instances are still alive.
	//
	// @since v0.26
	void UnloadPlugins(std::vector<LoadedPlugin> &plugins);

	// The world's `PluginGuiService`, created when missing. It is not
	// archivable and is transient, so neither it nor any plugin tree under it
	// reaches a save file or a Play snapshot.
	//
	// @since v0.26
	engine::ecs::Entity EnsurePluginGuiService(engine::ecs::Store &store);

	// Mirrors a plugin's folder as instances under a new `Plugin` instance.
	//
	// A folder becomes a `Folder`, or the script its `init.luau` describes.
	// `X.server.luau` is a `Script`, `X.client.luau` a `LocalScript`, and any
	// other `.luau` or `.lua` file a `ModuleScript`. The manifest's `main` is
	// always a `Script`. Every script carries its program, so `require` and
	// the entry run never read the world's source cache.
	//
	// @param plugin Whose folder. Fills `Tree` and `Files`.
	// @param store  The world the plugin runs against.
	// @return The scripts to run, `main` first and the rest in tree order.
	// @since v0.26
	std::vector<engine::ecs::Entity> BuildPluginInstances(LoadedPlugin &plugin, engine::ecs::Store &store);

	// Resolves a plugin's `require("./path")` over its instance tree, with
	// Luau's require-by-string rule: a leading dot or two dots start at the requiring
	// script's parent, `@self/` at the script itself. A path that would leave
	// the `Plugin` instance is refused with a message naming the plugin.
	//
	// @since v0.26
	bool ResolvePluginRequire(
		const LoadedPlugin &plugin,
		const engine::ecs::Store &store,
		engine::ecs::Entity requirer,
		std::string_view path,
		engine::ecs::Entity &module,
		std::string &error
	);

	// Where a plugin's `plugin:SetSetting` values persist: one JSON file per
	// plugin id under `ConfigRoot() / "plugin-settings"`.
	//
	// @since v0.26
	std::filesystem::path PluginSettingsPath(const PluginPresentation &plugin);

	// Script languages a dynamic native binding is visible to.
	// @since v0.21
	enum class PluginBindingLanguage : uint8_t {
		Luau = 1u << 0,
		JavaScript = 1u << 1,
		Both = (1u << 0) | (1u << 1),
	};

	// Bit mask of script languages accepted by one binding.
	using PluginBindingLanguages = uint8_t;
	// Native implementation invoked for a registered script binding.
	using PluginBindingFunction =
		std::function<bool(engine::script::HostArguments, engine::script::HostValue &, std::string &)>;

	// A move-only owner for dynamic script bindings. Destroying or closing it
	// removes every binding installed through it in one operation.
	// @since v0.21
	class PluginBindingScope {
	  public:
		PluginBindingScope() = default;
		~PluginBindingScope();

		PluginBindingScope(const PluginBindingScope &) = delete;
		PluginBindingScope &operator=(const PluginBindingScope &) = delete;
		// Transfers ownership of registered bindings and leaves the source closed.
		PluginBindingScope(PluginBindingScope &&other) noexcept;
		// Replaces this scope's registrations, closing its previous scope first.
		PluginBindingScope &operator=(PluginBindingScope &&other) noexcept;

		[[nodiscard]] bool
		// Registers one language-filtered binding until this scope closes.
		Add(std::string name,
			PluginBindingFunction function,
			std::string &error,
			PluginBindingLanguages languages =
				static_cast<PluginBindingLanguages>(PluginBindingLanguage::Luau));
		// Removes every binding registered through this scope.
		void Close();
		// Reports whether this scope still owns active registrations.
		bool IsOpen() const;

	  private:
		friend class PluginBindingRegistry;
		struct State;
		PluginBindingScope(std::shared_ptr<State> state, uint64_t owner);

		std::shared_ptr<State> Shared;
		uint64_t Owner = 0;
	};

	// The dynamic host-call table for one world and one run target.
	// @since v0.21
	class PluginBindingRegistry {
	  public:
		// Creates a registry restricted to one plugin execution target.
		explicit PluginBindingRegistry(PluginRunTarget target = PluginRunTarget::Studio);

		PluginBindingRegistry(const PluginBindingRegistry &) = delete;
		PluginBindingRegistry &operator=(const PluginBindingRegistry &) = delete;
		PluginBindingRegistry(PluginBindingRegistry &&) = delete;
		PluginBindingRegistry &operator=(PluginBindingRegistry &&) = delete;

		// Opens an RAII scope for a plugin instance's registrations.
		PluginBindingScope OpenScope();
		// Returns binding names callable by the requested script language.
		std::vector<std::string> Names(engine::script::Language language) const;
		// Invokes a named binding and returns its script-visible result or failure.
		bool Call(
			engine::script::Language language,
			std::string_view name,
			engine::script::HostArguments arguments,
			engine::script::HostValue &result,
			std::string &failure
		) const;
		// Installs the callback fired after the visible binding set changes.
		void OnChanged(std::function<void()> changed);
		// Returns the monotonic revision used to refresh binding consumers.
		uint64_t Revision() const;

	  private:
		std::shared_ptr<PluginBindingScope::State> Shared;
	};

	// The data and callbacks that make one native C++ plugin.
	//
	// A custom library registers this record. Studio copies it into every
	// execution context selected by `Manifest.Runs`.
	// @since v0.21
	struct CppPluginContext;
	// Native callback that initializes one plugin instance.
	using CppPluginOpen = std::function<bool(CppPluginContext &, std::string &)>;
	// Native callback that releases one plugin instance's resources.
	using CppPluginClose = std::function<void(CppPluginContext &)>;
	// Native per-frame callback for an active plugin instance.
	using CppPluginHeartbeat = std::function<bool(CppPluginContext &, float, std::string &)>;

	// Manifest and lifecycle callbacks supplied by a native plugin library.
	struct CppPluginDefinition {
		// Metadata that selects contexts and default plugin presentation.
		PluginManifest Manifest;
		// Callback invoked when Studio creates a plugin instance.
		CppPluginOpen Open;
		// Callback invoked before Studio destroys a plugin instance.
		CppPluginClose Close;
		// Periodic callback while the instance remains active.
		CppPluginHeartbeat Heartbeat;
	};

	// Studio-owned services exposed to one native plugin callback.
	struct CppPluginContext {
		// Editor that owns this plugin instance.
		Editor *Owner = nullptr;
		// ECS store for the plugin's current world role.
		engine::ecs::Store *WorldStore = nullptr;
		// Process-local world handle valid while the callback runs.
		engine::world::WorldId World;
		// Studio, edit-world, or playtest context receiving the plugin.
		PluginRunTarget Target = PluginRunTarget::Studio;
		// Plugin toolbar and widget state owned by the host.
		PluginPresentation *Presentation = nullptr;
		// Script-visible functions registered for this instance.
		PluginBindingScope *Bindings = nullptr;
	};

	// Native plugin instance and the state Studio owns around it.
	struct LoadedCppPlugin : PluginPresentation {
		// Registered callbacks and metadata copied into this instance.
		CppPluginDefinition Definition;
		// Instance-owned script binding scope.
		PluginBindingScope Bindings;
		// Callback context pointing at this instance's host resources.
		CppPluginContext Context;
		// Number of lifecycle or heartbeat failures for this instance.
		size_t Faults = 0;
	};

	// All native and script plugin instances attached to one Studio-owned world
	// role. Kept by pointer because binding scopes retain its registry address.
	// @since v0.21
	struct PluginRuntimeSet {
		// Creates the bindings and plugin storage for one world role.
		PluginRuntimeSet(PluginRunTarget target, engine::world::WorldId world);
		~PluginRuntimeSet();

		// Process-local world handle that owns these plugin instances.
		engine::world::WorldId World;
		// World role receiving this set's plugin instances.
		PluginRunTarget Target = PluginRunTarget::Studio;
		// Registry shared by bindings for this world role.
		PluginBindingRegistry Bindings;
		// Native plugin instances in registration order.
		std::vector<LoadedCppPlugin> Cpp;
		// Script plugin instances in manifest order.
		std::vector<LoadedPlugin> Scripts;
	};

	// A native definition registration. Keeping this handle keeps the
	// definition available; destroying it removes the definition.
	// @since v0.21
	class CppPluginRegistration {
	  public:
		CppPluginRegistration() = default;
		~CppPluginRegistration();

		CppPluginRegistration(const CppPluginRegistration &) = delete;
		CppPluginRegistration &operator=(const CppPluginRegistration &) = delete;
		// Transfers registry registration ownership and closes the source handle.
		CppPluginRegistration(CppPluginRegistration &&other) noexcept;
		// Replaces this registration and unregisters its previous entry first.
		CppPluginRegistration &operator=(CppPluginRegistration &&other) noexcept;

		// Unregisters the native plugin definition if this handle remains open.
		void Close();
		// Reports whether this handle still owns a registry entry.
		bool IsOpen() const;

	  private:
		friend CppPluginRegistration RegisterCppPlugin(CppPluginDefinition, std::string &);
		explicit CppPluginRegistration(uint64_t id) : Id(id) {}
		uint64_t Id = 0;
	};

	// Validates and registers a native plugin definition, returning its RAII handle.
	[[nodiscard]] CppPluginRegistration RegisterCppPlugin(CppPluginDefinition definition, std::string &error);
	// Returns registered native definitions in deterministic registration order.
	std::vector<CppPluginDefinition> RegisteredCppPlugins();
	// Returns the revision consumers use to detect native registry changes.
	uint64_t CppPluginRegistryRevision();

	// The allowed width range of one script-created toolbar control.
	// @since v0.20
	//@{
	inline constexpr float PLUGIN_TOOL_MINIMUM_WIDTH = 40.0f;
	inline constexpr float PLUGIN_TOOL_MAXIMUM_WIDTH = 320.0f;
	//@}

	// A custom toolbar tab saved by the toolbar editor.
	// @since v0.20
	struct ToolbarTabPreference {
		// Stable identity, presentation, placement, and ordering for the tab.
		//@{
		std::string Id;
		std::string Name;
		bool Visible = true;
		bool UserCreated = true;
		PluginToolbarPlacement Placement = PluginToolbarPlacement::Tabbed;
		size_t Order = 0;
		//@}
	};

	// A person's override for one plugin-owned toolbar item.
	// @since v0.20
	struct ToolbarItemPreference {
		// Stable item identity and the tab receiving it.
		//@{
		std::string Key;
		std::string Tab;
		//@}

		// Visibility, size, grid placement, and ordering overrides.
		//@{
		bool Visible = true;
		float Width = 92.0f;
		std::string Row;
		std::string Column;
		size_t Order = 0;
		//@}
	};

	// Persistent toolbar customization. Plugin declarations remain the defaults
	// and this sparse list rides over them.
	// @since v0.20
	struct ToolbarPreferences {
		// Sparse tab and item overrides owned by the user.
		//@{
		std::vector<ToolbarTabPreference> Tabs;
		std::vector<ToolbarItemPreference> Items;
		//@}
	};

	// One item in the toolbar composed for this frame.
	// @since v0.20
	struct ToolbarItemLocation {
		// Source indices, stable key, width, and composed order for one item.
		//@{
		size_t Plugin = 0;
		size_t Toolbar = 0;
		size_t Item = 0;
		std::string Key;
		float Width = 92.0f;
		size_t Order = 0;
		std::string ControlLabel;
		// Owned snapshot; changing source metadata requires toolbar layout invalidation.
		std::string Tooltip;
		//@}
	};

	// One grid cell. Multiple items are retained in declaration order if a
	// plugin deliberately assigns them to the same cell.
	// @since v0.20
	struct ToolbarCellView {
		// The named column and the controls assigned to it.
		//@{
		std::string Column;
		std::vector<ToolbarItemLocation> Items;
		//@}
	};

	// One named row in a composed toolbar grid.
	// @since v0.20
	struct ToolbarRowView {
		// The named row and its composed cells.
		//@{
		std::string Id;
		std::vector<ToolbarCellView> Cells;
		//@}
	};

	// One visible tab and its visible controls.
	// @since v0.20
	struct ToolbarTabView {
		// Identity, presentation, contents, and ownership of the composed tab.
		//@{
		std::string Id;
		std::string Name;
		std::vector<ToolbarRowView> Rows;
		bool UserCreated = false;
		std::string Label;
		std::string Context;
		//@}
	};

	// The cached toolbar projection drawn by the editor.
	// @since v0.20
	struct ToolbarLayoutView {
		// Permanent rows and selectable tabs in the composed layout.
		//@{
		std::vector<ToolbarRowView> PinnedRows;
		std::vector<ToolbarTabView> Tabs;
		//@}

		// Control-height rows the toolbar reserves: every pinned row, the tab
		// strip when there are tabs, and the tallest tab's rows.
		size_t VisualRows = 1;
	};

	// Pure toolbar model helpers used by the editor and its suite.
	// @since v0.20
	//@{
	float ClampPluginToolWidth(float width);
	std::string PluginIdentity(const PluginPresentation &plugin);

	// Builds the visible widget title and its stable ImGui identity.
	//
	// @return A label safe to use both with `Begin` and `DockBuilderDockWindow`.
	std::string PluginWidgetLabel(const PluginPresentation &plugin, const PluginWidget &widget);

	std::string
	PluginToolbarKey(const PluginPresentation &plugin, const PluginToolbar &toolbar, size_t index);

	// Whether a running plugin declares the widget that draws `panel`.
	bool HostsBuiltinPanel(const std::vector<PluginPresentation *> &plugins, BuiltinStudioPanel panel);

	// Turns a `PluginToolbar::Tab` target into the tab key `PluginToolbarKey`
	// gives that toolbar, splitting `<plugin id>/<toolbar id>` at the first `/`.
	//
	// @return The key, or empty when either half is missing.
	std::string PluginTabKey(std::string_view target);
	std::string PluginToolKey(
		const PluginPresentation &plugin,
		const PluginToolbar &toolbar,
		size_t toolbarIndex,
		const PluginButton &button,
		size_t itemIndex
	);
	ToolbarLayoutView
	ComposeToolbar(const std::vector<LoadedPlugin> &plugins, const ToolbarPreferences &preferences);
	ToolbarLayoutView
	ComposeToolbar(const std::vector<PluginPresentation *> &plugins, const ToolbarPreferences &preferences);
	bool
	LoadToolbarPreferences(const std::filesystem::path &path, ToolbarPreferences &out, std::string &error);
	bool SaveToolbarPreferences(
		const std::filesystem::path &path, const ToolbarPreferences &preferences, std::string &error
	);
	//@}

	// Creates the engine-owned native plugin that contributes Studio's standard
	// ribbon and the converted native panel adapters.
	// @since v0.21
	CppPluginDefinition MakeDefaultStudioPlugin();

	// Creates the engine-owned native plugin `atomic.explorer-properties`. It
	// owns the Explorer and Properties dock widgets, their toggles in Default
	// Studio's View tab, and their rows in the Windows menu, all declared as
	// plugin data rather than Default Studio built-ins.
	// @since v0.26
	CppPluginDefinition MakeExplorerPropertiesPlugin();

	// How many times a plugin may raise before it is switched off.
	//
	// **Small, because the failure is per frame.** A plugin whose heartbeat
	// throws does it again next frame and every frame after; three is enough to
	// tell a transient from a broken one and few enough that the log stays
	// readable.
	inline constexpr size_t PLUGIN_FAULT_LIMIT = 3;

	// The editor's half of the seam, for one plugin.
	//
	// **One per plugin rather than one shared**, because every call has to know
	// which plugin made it: a toolbar belongs to whoever created it, and a
	// shared surface would need the caller's identity on every call - which the
	// seam cannot supply and a plugin could forge.
	//
	// @param editor The editor answering.
	// @param plugin The plugin asking. Must outlive the surface.
	// @param store  The world exposed to the plugin.
	// @return The surface, for `Runtime::SetHost`.
	// @since v0.12
	std::unique_ptr<engine::script::HostSurface>
	MakePluginSurface(Editor &editor, LoadedPlugin &plugin, engine::ecs::Store &store);

	// Opens or closes the gate on the widget calls.
	//
	// **Set by the editor around a render invoke**, so "am I drawing" is a fact
	// about where the call came from rather than a promise the plugin makes. A
	// `plugin.Label` from a heartbeat would otherwise draw into whatever window
	// the editor happened to be building.
	//
	// @param surface The plugin's surface.
	// @param drawing Whether a render callback is on the stack.
	// @since v0.12
	void SetPluginDrawing(engine::script::HostSurface &surface, bool drawing);

	// Runs one deferred `ChangeHistoryService` call for a plugin.
	//
	// The same code a call made at a safe point runs, so a deferred undo
	// reconnects open script tabs exactly as an immediate one does.
	//
	// @param plugin    The plugin that made the call. Its surface must exist.
	// @param method    The member, without the service prefix.
	// @param arguments What it was passed.
	// @param result    The call's answer.
	// @param failure   Why it failed.
	// @return Whether it succeeded.
	bool RunPluginHistoryCall(
		LoadedPlugin &plugin,
		std::string_view method,
		engine::script::HostArguments arguments,
		engine::script::HostValue &result,
		std::string &failure
	);

	// Where plugins are looked for.
	//
	// `ConfigRoot() / "plugins"`, so it moves with the rest of the studio's
	// configuration and a test can point it somewhere else in one call.
	//
	// @return The directory, which may not exist.
	// @since v0.12
	std::filesystem::path PluginRoot();

	// Where the plugins that ship with Studio are staged.
	//
	// `Paths::Assets() / "plugins"`, or the stage's sibling `assets/plugins`
	// when the program runs from a folder beside the assets tree, the same rule
	// `DemosLoader::DefaultRoot` uses.
	//
	// @return The directory, which may not exist.
	std::filesystem::path BundledPluginRoot();

	// Points `BundledPluginRoot` somewhere else, for tests. An empty path
	// restores the staged folder.
	void SetBundledPluginRoot(const std::filesystem::path &root);

	// Parses a `plugin.json`.
	//
	// @param json  The file's contents.
	// @param out   Filled on success.
	// @param error Filled on failure.
	// @return `false` when the document is not a plugin manifest.
	// @since v0.12
	bool ParsePluginManifest(std::string_view json, PluginManifest &out, std::string &error);

	// Every plugin folder under `PluginRoot`, in name order.
	//
	// **Sorted, because a directory walk is not ordered.** Plugins run in this
	// order and one may build on what another left in the world, so an order
	// that changed between sessions would be a scene that came up differently
	// depending on the filesystem.
	//
	// A folder with no manifest is skipped in silence - it is somebody's notes,
	// not a broken plugin. One with a manifest that does not parse is returned
	// with its `Error` set, because that one *is* broken and saying so is the
	// point.
	//
	// @param root Where to look.
	// @return One entry per plugin folder, ordered by folder name.
	// @since v0.12
	std::vector<LoadedPlugin> DiscoverPlugins(const std::filesystem::path &root);

	// What Studio loads: the bundled plugins, then the installed ones.
	//
	// An installed plugin with a bundled plugin's identity takes its place, so
	// a person can replace a shipped plugin by installing their own copy. Both
	// kinds are listed and switched on or off the same way.
	//
	// @return Bundled plugins in folder order, then installed ones.
	std::vector<LoadedPlugin> DiscoverStudioPlugins();

	// Starts every discovered plugin against a world.
	//
	// **One `script::Runtime` each**, so a plugin cannot see another's globals
	// or spend another's step budget. A plugin whose entry script fails to run is
	// left with `Running` clear and its error kept; the rest still start.
	//
	// **The surface is installed before the entry script runs**, because a
	// plugin's top level is where it creates its toolbar - a host set afterwards
	// would be a global the chunk had already failed to find.
	//
	// @param plugins What `DiscoverPlugins` found, updated in place.
	// @param store   The world they run against.
	// @param surface Builds each plugin's host surface, or empty for a plugin
	//                that gets the world and no editor.
	// @param target  Whether the plugin runs in Studio or a play world.
	// @param world   The world identity associated with the runtime.
	// @param bindings Optional registry receiving plugin bindings.
	// @param compute Optional factory invoked with the runtime VM identity and ECS storage incarnation
	//                to provide a host-bound compute bridge.
	// @since v0.12
	void StartPlugins(
		std::vector<LoadedPlugin> &plugins,
		engine::ecs::Store &store,
		const std::function<std::unique_ptr<engine::script::HostSurface>(LoadedPlugin &)> &surface = {},
		PluginRunTarget target = PluginRunTarget::Studio,
		engine::world::WorldId world = {},
		PluginBindingRegistry *bindings = nullptr,
		engine::script::ComputeBridgeFactory compute = {}
	);

	// Beats every running plugin once.
	//
	// **One frame's delta, and a plugin that raises is counted rather than
	// stopped.** Past `PLUGIN_FAULT_LIMIT` it is switched off with its last
	// error kept - a plugin throwing sixty times a second is a log nobody can
	// read and a frame nobody can profile.
	//
	// @param plugins What `StartPlugins` started.
	// @param delta   Seconds since the last beat.
	// @return How many plugins were beaten.
	// @since v0.12
	size_t BeatPlugins(std::vector<LoadedPlugin> &plugins, float delta);

	// Starts, beats, and closes native definitions in one execution context.
	// Bindings are closed after `Close` returns, so plugin cleanup may still use
	// functions it registered during `Open`.
	// @since v0.21
	//@{
	void StartCppPlugins(
		std::vector<LoadedCppPlugin> &plugins,
		const std::vector<CppPluginDefinition> &definitions,
		engine::ecs::Store &store,
		PluginBindingRegistry &bindings,
		PluginRunTarget target = PluginRunTarget::Studio,
		engine::world::WorldId world = {},
		Editor *owner = nullptr
	);
	size_t BeatCppPlugins(std::vector<LoadedCppPlugin> &plugins, float delta);
	void StopCppPlugins(std::vector<LoadedCppPlugin> &plugins);
	//@}
}
