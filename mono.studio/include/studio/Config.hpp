#pragma once

// Where the studio keeps what a person configured, and how it reads and writes
// it.
//
// **One folder, outside the build, with one file per thing.**
//
//     ~/Documents/atomic-game-engine/studio/
//       preferences.json   what the interface looks like and how it behaves
//       cdn.json           the content origins and the order they are tried
//       recent.json        the last five projects opened
//       keybinds.json      what every action is bound to
//       layout.ini         where panels are docked
//
// Three decisions, and each replaced something worse:
//
// **Beside the content store, not beside the binary.** `studio-layout.ini`,
// `studio-content.ini` and `studio-keybinds.ini` lived in `Paths::Base()` -
// which is `.cache/build/<preset>/` for anybody working on the engine. So every
// `just build` against a different preset was a fresh install, and deleting the
// build directory threw away somebody's keybinds and their origin list. The CDN
// half already lives in `~/Documents/atomic-game-engine`; this is the other
// half of the same folder.
//
// **JSON rather than INI**, because these documents are no longer flat. A
// recent-projects list is an array and a source list is an array of records;
// the INI writer already had to invent an index-in-the-key convention to say so,
// and the reader had to parse it back. Every other document this repository
// writes for a person to read is JSON.
//
// **A read never fails for a missing file.** A fresh install has none of these,
// and that is the ordinary case rather than an error - every `Load` here answers
// `false` and leaves the caller's defaults alone, so nothing has to distinguish
// "not configured yet" from "configured to the default".
//
// ## What belongs here and what does not
//
// A preference is a thing **somebody set and expects to find again**. A command
// line flag is a thing they said *for one run*, so a flag always wins over the
// file and the file is never written from one - otherwise `--headless` once
// would make an editor headless forever.
//
// A signing seed does not belong here for the reason `ContentSources.hpp` gives
// at length: a seed sitting in a preferences file signs anything anybody drops
// into the content folder.
//
// @tier client

#include <engine/control/Server.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/datastore/Backend.hpp>
#include <engine/datastore/Provider.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Lifecycle.hpp>
#include <engine/world/SharedStoreFile.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <discord/Settings.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <vector>

namespace engine::render {
	class Renderer;
}

namespace studio {
	// A supported way to open a staged source document.
	enum class ExternalEditorKind : uint8_t {
		// The operating system's registered application for the file type.
		System,
		// Visual Studio Code's command-line launcher.
		VisualStudioCode,
		// The platform Notepad executable.
		Notepad,
		// A user-selected executable and argument template.
		Custom,
		// Zed's command-line launcher, opened at the caret's line.
		Zed,
		// Sublime Text's `subl` launcher, opened at the caret's line.
		SublimeText,
	};

	// How many external editor choices the settings page presents.
	inline constexpr size_t EXTERNAL_EDITOR_KIND_COUNT = 6;

	// The selected editor, how it is launched, and how its edits come back.
	//
	// Every source tab opened externally is staged as a file under
	// `StagingFolder`. Studio watches that file and writes its own edits back
	// into it, so both editors stay on the same text until one of them
	// changes it differently, which is a conflict the tab asks about.
	struct ExternalEditorSettings {
		// Which launch convention to use. VS Code by default, opened on the
		// staging folder so every synced script is in its explorer.
		ExternalEditorKind Kind = ExternalEditorKind::VisualStudioCode;
		// An executable path or command. Empty uses the selected preset's default.
		std::string Executable;
		// The Custom editor's arguments. `{file}`, `{line}` and `{column}` are
		// replaced, and double quotes keep a word with spaces together.
		std::string Arguments = "{file}";
		// Where staged documents live. Empty uses `workspace` beside the config
		// folder, `~/Documents/atomic-game-engine/workspace`.
		std::string StagingFolder;
		// Whether opening a script tab also opens it in the external editor.
		bool OpenOnOpen = false;
		// Whether a change made in the external editor is saved into the world
		// at once, rather than left as an unsaved edit in the tab.
		bool SaveOnChange = false;
	};

	// The folder every document below lives in.
	//
	// `~/Documents/atomic-game-engine/studio`, or the working directory when
	// there is no home to find - which is a container or a service account
	// rather than a person, and neither is a case to abort in.
	//
	// @return The directory, which may not exist yet.
	// @since v0.12
	const std::filesystem::path &ConfigRoot();

	// Points the config folder somewhere else.
	//
	// **For tests, and for a second editor on one machine.** Every path below is
	// derived from the root rather than computed, so this is the only override
	// there needs to be - and a suite that wrote into a real person's folder
	// would be a suite nobody could run twice.
	//
	// @param root Where to keep configuration. An empty path restores the
	//             default.
	// @since v0.12
	void SetConfigRoot(const std::filesystem::path &root);

	// One document's path.
	//
	// @param leaf The file name, `preferences.json` and the rest.
	// @return `ConfigRoot() / leaf`.
	// @since v0.12
	std::filesystem::path ConfigPath(std::string_view leaf);

	// Where this person's own controls are kept: beside the config folder, where the
	// client keeps them too, or inside a folder given with `SetConfigRoot`.
	//
	// @since v0.28
	std::filesystem::path InputProfileFolder();

	// Creates the config folder if it is not there.
	//
	// @return `false` when it could not be created, which is reported once by
	//         whichever write found out.
	// @since v0.12
	bool EnsureConfigRoot();

	// Reads one document.
	//
	// **A missing file is `false` with an empty `error`**, which is what lets a
	// caller tell "nothing configured" from "configured and unreadable" without
	// checking the filesystem itself. A malformed one fills `error` and is
	// never half-applied.
	//
	// @param leaf     The file name.
	// @param out      Filled on success.
	// @param error    Filled when the file is there and cannot be read.
	// @return `true` when a document was read.
	// @since v0.12
	bool ReadConfigDocument(std::string_view leaf, nlohmann::json &out, std::string &error);

	// Writes one document, creating the folder if it has to.
	//
	// Pretty-printed, because every one of these is a file somebody may open in
	// an editor and fix by hand - which is most of the reason for JSON over a
	// binary form.
	//
	// @param leaf     The file name.
	// @param document What to write.
	// @param error    Filled on failure.
	// @return `true` when it was written.
	// @since v0.12
	bool WriteConfigDocument(std::string_view leaf, const nlohmann::json &document, std::string &error);

	// The last few games opened, most recent first.
	//
	// @since v0.12
	struct RecentProjects {
		// How many are kept. The roadmap's number, and it is the right shape for
		// a menu: a list somebody scans rather than searches.
		static constexpr size_t LIMIT = 5;

		// The paths, most recent first. Never longer than `LIMIT`.
		std::vector<std::filesystem::path> Paths;

		// Puts one at the front.
		//
		// **Moved rather than added when it is already in the list**, which is
		// what "most recent" means - otherwise opening one file five times would
		// fill the menu with five copies of it and push out everything else.
		//
		// An empty path is ignored, because "no file" is the state a new game is
		// in and it is not a thing to return to.
		//
		// @param path The game file just opened or saved.
		void Remember(const std::filesystem::path &path);

		// Drops one, for a path that no longer exists.
		//
		// **Not done automatically on load**, and that is deliberate: a project
		// on a drive that is not plugged in right now is still a project
		// somebody wants in the list, and a menu that silently forgot it would
		// be worse than one with a row that says it is missing.
		//
		// @param path The entry to remove.
		void Forget(const std::filesystem::path &path);

		// Reads `recent.json`.
		//
		// @return `false` when there is nothing to read, leaving this empty.
		bool Load();

		// Writes `recent.json`.
		//
		// @return `false` when it could not be written.
		bool Save() const;
	};

	// Which panels were open when Studio last closed, kept in `panels.json`.
	//
	// **One set for every scene.** A panel is a tool of the person, so showing
	// another scene, playing it or stopping it opens and closes none.
	//
	// @since v0.28
	struct OpenPanels {
		// Panel id to whether it was open. A panel with no entry keeps its default.
		std::map<std::string, bool> Open;

		// Reads `panels.json`. A file from before v0.28 holds a set for each scene
		// and none that was the last, so it counts as nothing to read.
		//
		// @return `false` when there is nothing to read, leaving this empty.
		bool Load();

		// Writes `panels.json`.
		//
		// @return `false` when it could not be written.
		bool Save() const;
	};

	// Which faces a scale drag moves.
	//
	// **A preference rather than a modifier key**, because it is a decision
	// about how somebody builds rather than about one drag: an author laying out
	// a room wants walls to grow from the face they grabbed, and one adjusting a
	// symmetrical prop wants it to stay centred. Studio spells the second one
	// with a checkbox and this spells all three with a list, because the two
	// "both" answers differ in a way a checkbox cannot say.
	//
	// Declared here rather than beside `Editor::ToolMode` because `Preferences`
	// has to name it and this header is the one the editor includes rather than
	// the other way round.
	//
	// @since v0.13
	enum class ScaleSide : uint8_t {
		// Only the face that was grabbed moves. The opposite one stays exactly
		// where it is, which is what "drag this face" means and what makes a
		// wall grow into a room rather than through the one behind it.
		Side,

		// Both faces move by the increment, so the part grows by twice it and
		// stays centred where it was.
		Both,

		// Both faces move by half the increment. The part grows by the
		// increment and stays centred - which is what a snapped drag wants,
		// since the size lands on the step rather than on twice it.
		BothHalf,
	};

	// How many there are, for a list that iterates them.
	inline constexpr size_t SCALE_SIDE_COUNT = 3;

	// A stable name, for the ribbon's list and for the file.
	//
	// @param side Which one.
	// @return A view valid for the lifetime of the process.
	const char *Describe(ScaleSide side);

	// What the interface looks like and how it behaves, between sessions.
	//
	// **Deliberately not `EditorSettings`.** That struct is the command line -
	// what somebody asked for on one run - and this is what they configured. The
	// two overlap on purpose in a few places and the rule at every one of them
	// is the same: a flag given wins, and the file is never written from a flag.
	//
	// @since v0.12
	struct Preferences {
		// The interface's scale, as `--scale` sets it for one run.
		float Scale = 1.0f;

		// Whether the ground grid is drawn.
		bool ShowGrid = true;

		// Whether authored and running particle emitters are submitted to Studio
		// viewports. This changes only the editor's view, never the saved Enabled
		// property or a running world's simulation state.
		bool ShowParticleEmitters = true;

		// Whether the Explorer lists the services it hides by default.
		bool ShowHiddenServices = false;

		// Whether the Components panel draws components documented as hidden.
		bool ShowHiddenComponents = false;

		// The rest of the View menu's viewport toggles, kept with the grid
		// because they sit in the same menu and the same toolbar row.
		//@{
		bool ShowDirectionGizmo = true;
		bool ShowCursor = true;
		bool OrbitCamera = false;
		bool DirectionLocked = false;
		//@}

		// Whether Studio asks its renderer to cull clusters outside the current
		// level-of-detail range. The renderer remains responsible for its
		// projected-area choice inside that range.
		bool EnableLODCulling = true;

		// The ordered distances that force LOD 1, 2, then 3 as the minimum coarse
		// level, in studs.
		// They stay in preferences because they tune the editor's view rather than
		// the authored world.
		//@{
		float LOD1Distance = 30.0f;
		float LOD2Distance = 60.0f;
		float LOD3Distance = 120.0f;
		//@}

		// How far the edit viewport draws, in studs: its far clip plane. Large
		// so an imported place is visible end to end; a fast fly speed can still
		// push it further. Clamped to `MINIMUM_VIEW_DISTANCE` through
		// `MAXIMUM_VIEW_DISTANCE` on load.
		float ViewDistance = DEFAULT_VIEW_DISTANCE;
		static constexpr float DEFAULT_VIEW_DISTANCE = 24000.0f;
		static constexpr float MINIMUM_VIEW_DISTANCE = 50.0f;
		static constexpr float MAXIMUM_VIEW_DISTANCE = 1000000.0f;

		// How this machine's viewports upscale a world that is not in Play, before what its
		// Lighting says. A Play client has its own in Client Settings.
		//
		// @since v0.28
		// arch-waiver ecs-copy: this person's own choice, which goes before the world's.
		engine::scene::UpscaleOptions Upscale;

		// Whether Studio loads and saves the durable DataStore through the local
		// provider. Off by default so opening an authored world cannot write
		// external state without somebody choosing a location first.
		//
		// @since v0.22
		bool DataStoreEnabled = false;

		// The provider root. An empty path resolves to `stores` under Studio's
		// configuration folder, keeping the saved document portable between home
		// directory layouts.
		std::string DataStoreRoot;

		// Mock and live occupy separate subfolders. Studio defaults to mock so a
		// play test cannot touch live data through an optimistic default.
		engine::world::SharedStoreEnvironment DataStoreEnvironment =
			engine::world::SharedStoreEnvironment::Mock;

		// The provider assigned to Studio's default logical datastore.
		engine::datastore::Provider DataStoreProvider = engine::datastore::Provider::File;

		// The local provider's durable file format. Ignored by HTTP.
		engine::datastore::Backend DataStoreBackend = engine::datastore::Backend::Binary;

		// Plain HTTP provider connection. Ignored while the file provider is selected.
		std::string DataStoreHttpEndpoint = "127.0.0.1:8080";
		// Host name used when the HTTP data-store provider is selected.
		std::string DataStoreHttpHost = "localhost";
		// URL path prefix under which the HTTP data-store provider exposes stores.
		std::string DataStoreHttpPrefix = "/datastores/";
		// Authorization value sent with HTTP data-store requests when configured.
		std::string DataStoreHttpAuthorization;

		// The external application used by source tabs and its executable override.
		ExternalEditorSettings SourceEditor;

		// A code-field background chosen independently of the panel theme. Empty
		// follows the current theme.
		std::optional<unsigned int> ScriptBackground;

		// Whether code tabs reserve their right-hand minimap column.
		bool ScriptMinimap = true;

		// Whether a dragged handle snaps at all.
		//
		// **These three are `Editor::SnapEnabled`, `SnapDistance` and
		// `SnapDegrees`, spelled the same and holding the same numbers.** They
		// are here rather than duplicated because a step is the first thing
		// anybody changes and the last thing they want to set again tomorrow -
		// and a second pair of fields meaning the same thing is the debt the
		// root `AGENTS.md` calls the most expensive kind.
		bool SnapEnabled = false;

		// How far a dragged handle steps, in studs.
		float SnapDistance = 1.0f;

		// How far a rotation handle steps, in degrees.
		float SnapDegrees = 15.0f;

		// Which faces a scale drag moves. See `Editor::ScaleSides`.
		//
		// @since v0.13
		ScaleSide Sides = ScaleSide::Side;

		// Whether a dragged part turns to sit flat on what it lands on, and
		// whether the selection shows which way it faces. See
		// `Editor::DragAligns` and `Editor::ShowFacing`.
		//
		// @since v0.13
		//@{
		bool DragAligns = false;
		bool ShowFacing = false;
		//@}

		// Whether a handle edits the pivot offset rather than the placement.
		//
		// **A mode, because the handles are the same ones.** Roblox spells it
		// "Edit Pivot" and it is the same translate and rotate gizmo pointed at
		// `PivotOffset` - see `Editor::PivotEditing`.
		bool PivotEditing = false;

		// The loopback port the control surface offers in its panel.
		//
		// **Not whether it is listening.** A port is a preference and an open
		// socket is a decision somebody makes while working - `SECURITY.md` is
		// why the second is never restored from a file.
		//
		// **The engine's constant rather than a number written here**, which is
		// the mismatch v0.19 half-fixed: `Editor::ControlPortField` was changed
		// to read `DEFAULT_PORT` and this line, which overwrites it from a saved
		// configuration, was left at 8720. So a fresh editor's panel offered a
		// port `--mcp-port`'s help, `.mcp.json` and `RUNNING.md` all disagreed
		// with, and somebody who pressed Start got a bridge talking to nothing.
		int ControlPort = engine::control::DEFAULT_PORT;

		// The port the Web Dashboard panel offers. Whether the page runs is not kept either,
		// and `--dashboard` does not read this.
		int DashboardPort = engine::dashboard::DEFAULT_STUDIO_PORT;

		// The frame graph's auto-pause rules, armed at start-up.
		//
		// **Kept because a rule is written for a spike that has not happened
		// yet.** Somebody arms "pump events over 2 ms" precisely because they
		// cannot make the spike happen on demand, and a rule that has to be
		// retyped every session is one that is not armed when the spike
		// arrives.
		//
		// @since v0.19
		std::vector<engine::core::FrameTrigger> FrameGraphRules;

		// Which of the shipped worlds a new game opens with, by key.
		//
		// **Keys rather than flags, and a list rather than a bitfield.** The
		// catalogue is a table in `Editor.cpp` that gains a row whenever an
		// example is worth opening with, so a fixed set of booleans here would
		// have to be edited in step with it and a bit position would silently
		// change meaning when a row was removed. A key that no longer exists is
		// skipped on load and kept in the file, for `panelColours`' reason: a
		// world renamed back should not have lost the tick somebody put on it.
		//
		// **Empty means "never asked", not "none".** A file written before this
		// existed has no entry at all, and a new game with no worlds in it is an
		// empty black frame - so `Editor::DefaultWorldKeys` falls back to the
		// catalogue's own defaults rather than to nothing.
		std::vector<std::string> DefaultWorlds;

		// The four frame rates, in hertz. See
		// `Editor::InterfaceActiveHz` for what each one bounds and why they
		// combine as a minimum rather than as separate clocks.
		//@{
		float InterfaceActiveHz = 120.0f;
		float InterfaceIdleHz = 20.0f;
		float RendererFocusedHz = 120.0f;
		float RendererUnfocusedHz = 10.0f;
		// Decoupled Display, its frame rate (0 follows the monitor) and the
		// simulation tick rate a run uses when `--tick-rate` is not given.
		bool DecoupledDisplay = false;
		float DisplayRateHz = 60.0f;
		bool LatestFrame = false;
		double TickRate = 60.0;
		//@}

		// Bypasses every adaptive frame-rate ceiling without discarding the four
		// configured rates. Off by default, so an idle editor sleeps at the idle
		// rate instead of drawing the same picture as fast as the GPU allows.
		bool Uncapped = false;

		// Empty-world lifecycle settings shown in General Settings.
		//@{
		bool AutoManageWorlds = true;
		engine::world::IdleSleep IdleSleepMode = engine::world::IdleSleep::Timeout;
		float IdleCloseSeconds = static_cast<float>(engine::world::DEFAULT_IDLE_LIMIT_SECONDS);
		//@}

		// Whether `DefaultWorlds` came from a file rather than from nothing.
		// See the load path for why absent and empty are different answers.
		bool DefaultWorldsChosen = false;

		// What a panel was coloured, keyed by the title imgui identifies it with.
		//
		// **Here rather than in the layout ini, unlike the global theme.** The
		// global override is one line of numbers and belongs beside the palette
		// it overrides; this is a document - a map of maps that grows with every
		// panel somebody recolours - and the header above is explicit that JSON
		// is where documents go and the INI convention for saying so was the
		// thing that replaced.
		//
		// **Absent means "the theme", not "black".** A panel with no entry draws
		// exactly as it did before anybody could colour one, which is what keeps
		// this feature something somebody opts into per panel rather than a
		// second set of defaults to maintain.
		//
		// **Transparently comparable, so a lookup by `const char *` builds no
		// string.** `PanelColoursFor` runs once per panel per frame - about
		// twenty-five times - and a plain `std::map<std::string, ...>` converts
		// the literal to a `std::string` on every one of them, which for a title
		// past the small-string limit is a heap allocation inside the interface
		// build. `std::less<>` orders identically, so nothing on disk moves.
		//
		// @since v0.13
		std::map<std::string, engine::ui::ThemeColours, std::less<>> PanelColours;

		// What Discord is told the editor is doing, and whether it is told
		// anything at all.
		//
		// **Here rather than in the `discord` flag table, unlike the other
		// three programs.** The header above says why: an editor persists what
		// somebody configured in a document it owns, and the Discord Presence
		// page is the interface for this one. The client, the server and the
		// origin have no such page, so they read the same struct off flags -
		// `discord::SettingsFromFlags` - and the studio deliberately does not
		// declare that table. A command-line switch that the tab then
		// contradicted would be worse than no switch.
		//
		// Off with no application id, so an install nobody configured opens no
		// socket and publishes nothing.
		//
		// @since v0.17
		discord::Settings Discord;

		// Reads `preferences.json`, leaving anything it does not mention alone.
		//
		// @return `false` when there is nothing to read.
		bool Load();

		// Writes `preferences.json`.
		//
		// @return `false` when it could not be written.
		bool Save() const;
	};

	// The minimum-coarse-level distances exactly as the renderer and Studio's
	// overlays consume them.
	// Keeping this conversion shared makes a live preference edit reach rendering,
	// debug rings, and active-LOD labels through the same ordered values.
	//
	// @param preferences The current Studio preferences.
	// @return The LOD 1, 2, and 3 minimum-coarse-level distances in render order.
	// @since v0.25
	std::array<float, 3> LodMinimumDistances(const Preferences &preferences);

	// Pushes the mesh LOD preferences into the renderer, which every view it
	// draws then uses. Called when the preferences load and whenever the
	// Settings page edits them, never per frame.
	//
	// @param preferences The current Studio preferences.
	// @param renderer    The renderer drawing Studio's viewports.
	// @since v0.26
	void ApplyLodPreferences(const Preferences &preferences, engine::render::Renderer &renderer);
}
