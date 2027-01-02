#pragma once

// The editor: a universe you can see, a tree you can rearrange, and a game file
// at the end of it.
//
// **`RunService:IsStudio()` is true here and in no other program.**
// `script/Runtime.hpp` has carried that sentence since v0.6, with the default
// set to false on the grounds that editor-only behaviour must never appear in a
// shipped game because a default was optimistic. This is the thing that sets
// it.
//
// **The universe is the game and a world is a scene.** `LuauBindings.hpp`
// already maps `game` to `world::Universe` and `workspace` to the world a
// script runs on; the explorer draws exactly that, so what an author sees in
// the tree and what a script reaches through `game` are the same object rather
// than two models kept in step.
//
// **Nothing in this program is world state.** Selection, expansion, which
// panels are open, where the camera is - none of it enters a store, crosses a
// bus, or reaches a snapshot. That is `ui/AGENTS.md`'s rule and it is the
// reason Stop can throw the whole universe away and restore it without the
// editor losing its place.
//
// **Run and Play are Roblox's, including the part people forget.** Pressing
// Play takes a snapshot, runs the game, and pressing Stop *restores the
// snapshot* - so an author's scene is not whatever their scripts left behind.
// `world::Universe::Save` and `Load` are exactly that operation and already
// exist; this program is the first caller with a reason to use them.

#include <engine/angview/View.hpp>
#include <engine/assets/AssetKind.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/control/HookClient.hpp>
#include <engine/control/Server.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/delivery/IntakeBudget.hpp>
#include <engine/delivery/Uploader.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/SettingsMenu.hpp>
#include <engine/render/FrameResult.hpp>
#include <engine/render/GroundGrid.hpp>
#include <engine/render/ImageGraphStatistics.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/diagnostics/DebugPanels.hpp>
#include <engine/render/diagnostics/FrameStatistics.hpp>
#include <engine/render/presentation/PresentationDamage.hpp>
#include <engine/render/presentation/PresentationSchedule.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/Language.hpp>
#include <engine/script/MeshSource.hpp>
#include <engine/script/SourceDiagnostic.hpp>
#include <engine/ui/Interface.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/DataStore.hpp>
#include <engine/world/Lifecycle.hpp>
#include <engine/world/Universe.hpp>

#include <array>
#include <atomic>
#include <client/Accessibility.hpp>
#include <client/Options.hpp>
#include <cstdint>
#include <deque>
#include <discord/Link.hpp>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/AssetCatalogue.hpp>
#include <studio/AssetGrounding.hpp>
#include <studio/CodeMetrics.hpp>
#include <studio/CommandList.hpp>
#include <studio/Commands.hpp>
#include <studio/Complete.hpp>
#include <studio/Config.hpp>
#include <studio/ContentResidency.hpp>
#include <studio/ContentSources.hpp>
#include <studio/Diagnostics.hpp>
#include <studio/Export.hpp>
#include <studio/Hierarchy.hpp>
#include <studio/ImageComposerAssignment.hpp>
#include <studio/Operators.hpp>
#include <studio/PluginReload.hpp>
#include <studio/Plugins.hpp>
#include <studio/Preview.hpp>
#include <studio/Projection.hpp>
#include <studio/RobloxImport.hpp>
#include <studio/SelectionTracking.hpp>
#include <studio/StatusBar.hpp>
#include <studio/ViewportDiagnostics.hpp>
#include <studio/Viewports.hpp>
#include <studio/Widgets.hpp>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct SDL_Window;
union SDL_Event;
struct ImGuiInputTextCallbackData;

// **Forward-declared rather than including imgui here.** `Editor.hpp` is
// included by every panel and by the tests, and dragging imgui in to name one
// parameter type would make a headless suite compile a UI library.
struct ImGuiTableSortSpecs;

// **Forward-declared rather than including imgui here.**  is
// included by every panel and by the tests, and dragging imgui into all of them
// to name one parameter type would make a headless suite compile a UI library.
struct ImGuiTableSortSpecs;

namespace engine::core {
	struct MemoryRow;
}

namespace engine::examples {
	struct DemoEntry;
}

namespace engine::net {
	struct Endpoint;
}

namespace engine::script {
	class BreakpointHost;
	class Runtime;
}

// **Forward-declared, and held through `EditorState`.** Each of these headers
// brings much of the renderer or the scene with it, and this header is in
// every Studio file, so including them here recompiled all of Studio for any
// change to a draw payload, a light or a wormhole. A file that uses one
// includes its header; `src/EditorState.hpp` defines the members.
namespace engine::scene {
	struct DrawInstance;
	struct FlipbookFacts;
	struct CollisionShapes;
	class PlanetMap;
	struct SurfaceAppearance;
	struct ShaderSource;
	struct MeshSource;
	struct Camera;
}

namespace engine::game {
	struct UniverseFileOptions;
	struct PropertyValue;
	struct PreparedWorldImport;
	struct InstanceDocumentIdentity;
	struct GameInfo;
	enum class WorldImportPhase : uint8_t;
}

namespace engine::imagegraph {
	struct Document;
	struct InputOverride;
	class Content;
}

namespace engine::gui {
	class Router;
	struct GuiEvent;
	class Compiled;
}

namespace engine::render {
	class Renderer;
	class PortalImageHost;
	struct View;
	struct SurfaceView;
	struct ParticleFrame;
	class LightPathGeometry;
	class ShaderLibrary;
	class ShaderCompiler;
	struct ShaderCompilation;
	enum class ShaderEdits : uint8_t;
	class EditableMeshUploader;
	class EditableImageUploader;
	class ImageGraphMeshUploader;
	class InterfacePass;
	class ViewportFrames;
	class AdornmentPointerRouter;
	struct AdornmentLine;
	struct AdornmentFace;
	class AdornmentGeometry;
}

namespace engine::world {
	struct WorldPoint;
}

namespace engine::vegetation {
	struct SpeciesRecipe;
	struct VegetationLayer;
}

namespace studio::frame_graph_detail {
	struct FlameGeometry;
}

namespace client {
	struct DecodedContent;
	class LiveImageGraphs;
}

namespace studio {

	struct ComponentPanelProbe;
	struct PhysicsPanelProbe;
	struct UiAuthoringProbe;
	struct ToolsProbe;
	struct ViewportCameraProbe;
	struct FactoryPluginProbe;
	struct RobloxImportProbe;
	struct PlayedInputAdapter;
	struct EditorState;
	struct EffectGraphView;
	struct EffectTimelineView;
	struct FetchedCells;
	struct RobloxBuiltPlace;
	struct StagedGame;
	class PlayLink;
	struct ProfiledRuntime;
	class ScriptEditCapture;
	class ScriptEditWindow;
	struct ImageComposerState;
	struct AssetPipelineState;
	struct ReadyAsset;
	class ProceduralEditor;
	struct ProceduralPanelState;
	class DataFactoryHost;
	class TeamCreate;
	struct WeatherAudio;

	using engine::ecs::Entity;
	using engine::world::WorldId;

	// Bytes a second in each direction, over a measured window.
	//
	// @since v0.10
	struct NetworkRates {
		// The measured rates, in bytes a second.
		//@{
		double DownPerSecond = 0.0;
		double UpPerSecond = 0.0;
		//@}

		// How long the window actually was. Zero means there is not one yet,
		// which the panel says rather than drawing a zero that looks like idle.
		double WindowSeconds = 0.0;
	};

	// What crossed the wire over the last few seconds, and when.
	//
	// **A short ring, because a total cannot say whether a transfer is
	// moving.** Bytes-since-start divided by editor-uptime is a number that
	// only falls, and it is useless at the moment somebody actually asks - "is
	// this download progressing". `cdn::Dashboard` makes the same decision at a
	// minute's resolution for a terminal; this is the same arithmetic at the
	// resolution a panel is read at.
	//
	// **Holds no clock.** Every sample is stamped with a time the caller passes
	// in, which is `net`'s and `assets::Grant`'s standing rule and is what lets
	// a suite state ten seconds of traffic rather than wait them out.
	//
	// @since v0.10
	struct NetworkSamples {
		// How many seconds of history the ring holds, at one sample a second.
		static constexpr size_t CAPACITY = 8;

		// The shortest gap between two samples.
		static constexpr double INTERVAL = 1.0;

		// One reading of the running totals.
		struct Sample {
			// When it was taken, and the running totals at that moment.
			//
			// **Totals rather than deltas**, so a rate is a subtraction between
			// any two samples - which is what lets the window be resized without
			// the history meaning something different.
			//@{
			double Seconds = 0.0;
			uint64_t Down = 0;
			uint64_t Up = 0;
			//@}
		};

		// The ring of readings, oldest to newest by way of `At`.
		std::array<Sample, CAPACITY> Points{};

		// Where the newest sample is.
		size_t At = 0;

		// How many of the ring's entries hold a reading.
		size_t Filled = 0;

		// Records the running totals, if enough time has passed.
		//
		// @param nowSeconds Seconds since the editor started.
		// @param down Bytes fetched over this client's life.
		// @param up Bytes uploaded over this uploader's life.
		void Observe(double nowSeconds, uint64_t down, uint64_t up);

		// What crossed per second across the whole window.
		//
		// The oldest sample against the newest rather than the last two: a pair
		// one interval apart is one frame's noise, and what the panel is being
		// read for is whether a transfer is moving.
		//
		// @return The rates, with a zero window when there are fewer than two
		//         samples.
		NetworkRates Rates() const;
	};

	// One asset the worlds actually use, and what uses it.
	//
	// **One entry per asset rather than per instance**, which is the whole shape
	// of the gallery: a texture on forty parts is one tile with `x40` on it.
	//
	// @since v0.10
	struct GalleryEntry {
		// The name the property holds.
		engine::core::Name Asset;

		// What kind of content that name is, from the property that named it.
		engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;

		// **Which property is using it - the caption that carries the
		// information.** Four tiles reading "SurfaceAppearance" say nothing;
		// "ColorMap" and "NormalMap" say everything.
		std::string Property;

		// Where the first user lives, so a click can select in that world.
		engine::world::WorldId World;

		// Store incarnation in which the entry was scanned.
		uint64_t StoreIdentity = 0;

		// The first instance found using it.
		Entity First;

		// How many instances use it.
		size_t Uses = 0;
	};

	// An asset asked for and not yet arrived.
	//
	// @since v0.10
	struct PendingDownload {
		// What was asked for, and the handle to ask about it.
		//
		// **The name is kept even though the id is the handle**, because a panel
		// showing what is in flight has to name the asset and a `RequestId` is a
		// number nobody can read.
		//@{
		std::string Name;
		engine::delivery::RequestId Id;
		//@}
	};

	// What the editor is doing to the game right now.
	//
	// @since v0.7
	enum class RunMode : uint8_t {
		// Nothing is running. Scripts are text, the universe does not tick, and
		// every edit is authoring.
		//
		// **The universe genuinely does not tick**, which is worth stating
		// because the alternative looks harmless: a world that simulated while
		// being edited would settle physics under an author's hands, so a part
		// placed in the air would be on the floor by the time they looked away.
		Edit,

		// The server's scripts run - `Script`, not `LocalScript` - with
		// `IsServer()` true and `IsClient()` false. Roblox's "Run".
		Server,

		// Both halves in one process, the arrangement `HostRole::OfBoth`
		// describes and `mono.unified_tests` proves. Roblox's "Play".
		Play,
	};

	// A stable name for a mode, for a menu and a log line.
	//
	// @param mode The mode.
	// @return A view valid for the lifetime of the process.
	const char *Describe(RunMode mode);

	// Where an edit made in a world actually lands.
	//
	// **There is no separate routing behind this, and that is the design rather
	// than a gap.** A `Play` run already puts the client in a world of its own -
	// see `PlayLink::ReplicaWorld` - so "does this edit hit the server or this
	// client" is answered by which world the explorer is pointed at, for every
	// client at once and without a second path through the command log. What the
	// panels owe an author is to *say* which one they are in, because the two
	// trees look identical and what happens to an edit does not.
	//
	// @since v0.15
	enum class EditAuthority : uint8_t {
		// An authored scene, or the server half of a run. The edit is the
		// truth, and replication carries it to every client.
		Authoritative,

		// A `Play` run's client view. The edit changes this one client, is
		// never sent, and lives until the authority next mentions that row -
		// which for anything replicated is the next delta. A change that
		// appears to stick is one to a property `replication::LocalToTheClient`
		// keeps off the wire in the first place.
		ClientLocal,
	};

	// A stable name for an authority, for a badge and a log line.
	//
	// Short enough to sit inline after a class name, because that is the one
	// place it has to fit: a properties header already spends its width on the
	// class and the world.
	//
	// @param authority The authority.
	// @return A view valid for the lifetime of the process.
	const char *Describe(EditAuthority authority);

	// Every panel that can be given colours of its own.
	//
	// **The titles imgui keys the windows on**, which is also what the layout
	// ini and `Prefs.PanelColours` use - one name for a panel everywhere rather
	// than a display name beside an identifier that has to be kept in step.
	//
	// **This list and the `Skinned` calls in `DrawInterface` have to agree**, and
	// nothing enforces it: a panel added to one and not the other is a panel the
	// settings page offers to colour and nothing colours, or the reverse. Both
	// live in `Interface.cpp`, next to each other, for that reason. A plugin's
	// dock widget is deliberately absent - a plugin colours its own, from Luau,
	// and a list of them here would be a list that changes as plugins load.
	//
	// @return The titles, valid for the lifetime of the process.
	// @since v0.13
	std::span<const char *const> SkinnablePanels();

	// One line in the output panel.
	//
	// @since v0.7
	struct Message {
		// What it says.
		std::string Text;

		// Whether it is an error, a warning or ordinary progress. Drawn as a
		// colour, which is the only thing the panel does with it.
		engine::core::LogLevel Level = engine::core::LogLevel::Info;

		// A number that only ever goes up, and never repeats.
		//
		// **What a selection is made of, because an index is not stable.** The
		// list is a deque trimmed from the *front* at `OUTPUT_LIMIT`, so the
		// line at index 40 is a different line a moment later - a selection
		// held as indices would slide up the log while somebody read it.
		//
		// @since v0.13
		uint64_t Serial = 0;
	};

	// Everything the command line decides.
	//
	// @since v0.7
	struct Options {
		// Window width in logical pixels, before display scaling.
		int Width = 1600;

		// Window height in logical pixels. The window is resizable, so this is
		// where it starts and not where it stays.
		int Height = 900;

		// The game file to open at start-up, or empty for a new game.
		std::filesystem::path Game;

		// How many frames the CPU may queue ahead of the GPU.
		//
		// **Two by default, trading one frame of input latency for overlap.**
		// `render::Renderer::Initialise` carries the argument. At one,
		// `SDL_SubmitGPUCommandBuffer` blocks until the GPU has finished the
		// previous frame, so a GPU-bound scene shows up as time in the `submit`
		// span. At two the CPU can record the next frame while the GPU finishes.
		//
		// @since v0.14
		int FramesInFlight = 2;

		// Start with Decoupled Display on, from `--decoupled-display`.
		bool DecoupledDisplay = false;

		// Clients each Play opens, from `--play-clients`. Clamped to
		// `Editor::MAXIMUM_COMMAND_LINE_PLAY_CLIENTS`; the menu offers fewer.
		int PlayClients = 1;

		// A Rojo project or universe file to sync once the scene exists.
		//
		// **So that an external project can be checked without a person driving
		// the menu.** A sync is otherwise a file prompt and two clicks, which
		// makes "does this repository still sync" a thing nobody verifies -
		// with this it is one command, and with `--headless --frames` it is one
		// a build server can run.
		//
		// Taken from `--rojo`, or from `ATOMIC_ROJO_PROJECT` when the flag is
		// absent: the flag is for one run and the variable is for a shell
		// somebody works in all day, which is `studio/Config.hpp`'s split
		// applied to an environment rather than to a preferences file. Nothing
		// writes it back.
		//
		// A `*.universe.json` file syncs every world it names; anything else is
		// read as one project into the active scene.
		//
		// @since v0.14
		std::filesystem::path RojoProject;

		// Read staged data from here instead of from beside the binary.
		std::filesystem::path Assets;

		// Simulation ticks per second while running. `TickRateAuthored` says
		// `--tick-rate` set it, so the preference does not replace it.
		double TickRate = 60.0;
		bool TickRateAuthored = false;

		// The network every Play client is on, from `--net-profile` and its two
		// companions. Off hands messages straight across.
		//
		// @since v0.28
		engine::net::NetworkSetup Network;

		// Everything imgui draws is multiplied by this. See
		// `ui::InterfaceSettings::Scale`.
		float Scale = 1.0f;

		// Whether `--scale` was given, rather than `Scale` merely holding a
		// number.
		//
		// **A run that named a scale outranks the preferences file and the
		// display both.** Without this there is no way to tell "the default" from
		// "one point zero, deliberately", so either the flag would be ignored or
		// the saved preference would be.
		bool ScaleAuthored = false;

		// -1 runs until the window is closed. A frame budget is what makes the
		// editor usable from a test or a CI job - and what lets a capture be
		// taken of a known frame rather than of whenever somebody looked.
		int64_t MaximumFrames = -1;

		// Which mode to start in, rather than Edit.
		//
		// **What makes the run cycle testable without a person.** A headless run
		// that could only sit in Edit mode would exercise loading and rendering
		// and nothing else; starting in Play runs the game's scripts, ticks its
		// worlds and draws the result - which is the half a capture can check.
		RunMode StartIn = RunMode::Edit;

		// Open the statistics and frame-graph panels at start-up.
		//
		// **The client's two flags, spelled the same.** `client --stats
		// --graph` is how the demo is run with both panels open, and an editor
		// that needed a different pair of words for the same two panels would
		// be a second thing to remember. They also make the panels reachable
		// without a keyboard, which is what lets a capture prove they draw.
		bool ShowStatistics = false;

		// The frame graph, which is the second of the two panels above.
		bool ShowFrameGraph = false;

		// Open every panel at start-up, as View > Show Every Panel does. A
		// headless run with this draws every panel, which is how a smoke run
		// reaches panels no command opens.
		bool ShowEveryPanel = false;

		// Select the frame graph's docked tab on its first submitted frame.
		//
		// Kept separate from `ShowFrameGraph`: a panel restored as open from
		// preferences must not steal focus on every launch, while an explicit
		// `--graph` request should put the requested panel in front.
		bool FocusFrameGraph = false;

		// The assets manager, open at startup.
		//
		// **The same reason the two above take flags**, said in their own
		// comment: it makes the panel reachable without a keyboard, which is
		// what lets a capture prove it draws. A panel that had only ever been
		// compiled is what the roadmap's own `[~]` on this one was about.
		//
		// @since v0.10
		bool ShowAssetsPanel = false;

		// The loopback port the control server listens on, or -1 for off.
		//
		// **Off by default, and that is the security boundary.** This surface
		// runs scripts, writes properties and saves files on behalf of whatever
		// connects to it. A port that opened itself because the editor started
		// would be one nobody chose; `--mcp-port` is the choosing.
		//
		// Zero means "any free port", which is what a launcher wants - the one
		// actually bound is logged and reported by `engine_info`.
		int ControlPort = -1;

		// The loopback port the profilers are shown on as a page in a browser, or -1 for
		// off. Zero takes any free one, which is logged.
		//
		// @since v0.28
		int DashboardPort = -1;

		// The loopback port programs outside the engine feed virtual devices through, or -1
		// for closed. Zero lets the system choose.
		int DeviceBridgePort = -1;

		// Where the bridge's token is. Empty takes a private folder of this user.
		std::string DeviceBridgeToken;

		// Uses an empty universe for external data-factory lifecycle calls.
		// Normal Studio launches leave this false and retain their normal worlds.
		bool DataFactory = false;

		// What a game's server scripts may reach while it runs or plays here.
		// Nothing by default. Play's clients, plugins and the command bar reach
		// nothing.
		engine::game::ScriptNetwork ScriptAccess;

		// How many viewport panels are open at start-up, counting the main one.
		//
		// **Reachable without a person, for `Headless`'s reason.** The panels
		// run headless and only the drawing is skipped, so a flag is what lets
		// a capture prove that N viewports really do draw N worlds - a thing no
		// screenshot can show on a machine somebody else is using.
		//
		// More than the editor has panels for creates them; one or zero leaves
		// the extras closed. See `Editor::AddViewport`.
		size_t StartViewports = 1;

		// Write a frame-graph snapshot here when the run ends.
		//
		// **What makes the editor's own frame profilable without a person
		// watching it.** The panel shows the frame in front of you, which is no
		// use for a cost that only appears while a window is being dragged -
		// the hands are busy and the panel is being resized along with
		// everything else. A snapshot carries the recent *worst case* per span,
		// so a run that was resized throughout says which span the resizing
		// went into.
		//
		// Implies the frame graph: collection is off unless something is
		// reading it.
		// Write a heap report here when the run ends. Empty writes none.
		//
		// Turning it on turns heap sampling on, exactly as `ProfileSnapshot`
		// turns frame collection on.
		//
		// @since v0.18
		std::filesystem::path HeapReport;

		// Where to write one frame's span tree, and the switch that turns frame
		// collection on at all. Empty means neither.
		std::filesystem::path ProfileSnapshot;

		// Where to write the run's folded span stacks, each with its own time
		// rather than its children's. Empty folds nothing. It turns frame
		// collection on exactly as `ProfileSnapshot` does.
		std::filesystem::path ProfileFolded;

		// How long a world with nobody in it keeps ticking before it closes.
		//
		// **On the command line because five minutes is untestable.** The
		// default is a person's idea of "a while"; a check that a world closes
		// at all cannot wait for it, and neither can somebody demonstrating the
		// lifecycle.
		float IdleCloseSeconds = 300.0f;
		// Whether the idle delay was supplied on the command line.
		bool IdleCloseSecondsAuthored = false;

		// Run with no window at all.
		//
		// **What makes the editor drivable by something that is not a person.**
		// The whole state machine still runs - the game loads, the panels lay
		// themselves out, Play starts the scripts, the world renders - and none
		// of it needs a display, a compositor or an unattended machine to be
		// left alone. A scripted control or an agent gets the same editor and
		// reads `--capture` instead of a screen.
		//
		// Needs `--frames`, because a headless run has no window to close.
		bool Headless = false;

		// Force uncapped presentation for this run, overriding saved ceilings and
		// disabling pacing controls. A benchmark's flag: pass it when the number
		// being read is the maximum presentation throughput. False leaves the
		// preferences in charge, and fresh preferences are capped.
		bool Uncapped = false;

		// Write the world the viewport is showing to this file, then carry on.
		//
		// **Taken on the last frame of a `--frames` budget**, so a run that asks
		// for both produces exactly one image of a known frame. On its own it is
		// taken once, a few frames in - early enough to be useful and late
		// enough that the layout and the first scene have settled.
		std::filesystem::path Capture;

		// Which world the capture should be of, or empty for whichever the
		// active viewport is showing.
		//
		// **Because a count is not a picture, and every check this editor could
		// run headlessly was a count.** A change to how geometry is scaled,
		// centred or culled produces an identical "13 placed, 7 meshes, 16
		// textures, 0 unresolved" whether the models are right, squashed,
		// inside-out or invisible. Naming the world lets a smoke test shoot the
		// one scene built to show content.
		//
		// A name that no world answers to leaves the capture on the active
		// viewport rather than failing: a capture is a diagnostic, and one that
		// aborted a run because a scene was renamed would be worse than one that
		// photographs the wrong thing.
		//
		// @since v0.10
		std::string CaptureWorld;

		// Team Create at start-up, for scripted checks and quick sessions.
		// `TeamHost` hosts on that port (0 picks one); `TeamJoin` dials a
		// `host:port`. `TeamName` is the name collaborators see.
		int TeamHost = -1;
		std::string TeamJoin;
		std::string TeamName;

		// Start the editor camera here, looking at the origin, as `X,Y,Z`.
		std::string CameraStart;

		// Open the Asset Pipeline panel on a new pipeline of this name.
		std::string AssetPipelineStart;

		// Press Bake once on that pipeline at startup.
		bool AssetPipelineBake = false;

		// A bundled demo to add as a world at start-up, by file name, or empty.
		// It is what the Demos menu does, reachable without a window
		// so a headless run can measure one demo.
		std::string Demo;

		// Seconds to advance the animation clock by per frame, or 0 to measure it.
		// See `Editor::SampleFrame`.
		//
		// **What makes one capture comparable with another, and without it this
		// program cannot check a rendering change at all.** The clock is
		// accumulated from the *measured* frame delta, so frame four hundred lands
		// on a different animation phase every run - and the animated part of a
		// scene is precisely where a rendering change shows. Two captures of one
		// unchanged world differed by twelve percent of their bytes, which is
		// larger than most changes anybody would want to check for.
		//
		// **Set for a headless capture and left alone otherwise.** A person watching
		// wants the clock to follow the wall, because that is what makes a ripple
		// move at the speed it was authored at. Nobody is watching a headless
		// capture; it exists to be compared.
		//
		// @since v0.15
		double FixedAnimationStep = 0.0;

		// How many levels of surface-seen-in-surface to resolve, or 0 to let the
		// world and the renderer decide.
		//
		// **An override and not a setting.** The world says how deep its own
		// mirrors go through `workspace.SurfaceBounces`, and where it says
		// nothing the renderer uses its own depth.
		//
		// **Each level multiplies the passes rather than adding one**, since the
		// levels became a recursion: `panes × (panes - 1) ^ (levels - 1)`. So
		// this is for measuring one depth against another on a scene, which is
		// what it was added to do, rather than for turning the engine up.
		//
		// @since v0.15
		int SurfaceBounces = 0;
	};

	// One staged document and the last content shared by Studio and an external
	// editor.
	struct ExternalDocument {
		// The file watched for external writes.
		std::filesystem::path Path;
		// The last content known to be equal in Studio and on disk.
		std::string Baseline;
		// The last observed write stamp.
		std::filesystem::file_time_type Written{};
		// Whether both editors changed the baseline differently.
		bool Conflict = false;
		// Last external content observed while the conflict was active.
		std::string ConflictingText;

		// Whether this tab currently has a staged external document.
		bool Active() const {
			return !Path.empty();
		}
	};

	// One open script tab.
	//
	// @since v0.7
	struct OpenScript {
		// The world it lives in, because two worlds may hold scripts with the
		// same path and closing one must not save over the other.
		WorldId World;

		// The instance, so the tab follows renames and saved scripts close on
		// deletion.
		Entity Instance;

		// Identity used to reconnect an unsaved buffer after undo restores it.
		EditId RecoveryId;

		// The opening identity keeps the window stable when the instance is rebuilt.
		WorldId WindowWorld;
		// The instance portion of the original window identity.
		Entity WindowInstance;
		// Distinguishes tab lifetimes when a plugin closes and reopens a window.
		uint64_t FactoryTabIdentity = 0;

		// Whether this tab writes a `ShaderSource` rather than `SourceCache`.
		bool Shader = false;

		// The language whose source was opened, even if the instance later switches.
		bool JavaScript = false;

		// The asset-relative path its text is filed under.
		engine::core::Name Path;

		// The text being edited. Written back into the world's
		// `script::SourceCache` on save, and nowhere else - an editor that
		// wrote to the store on every keystroke would make undo the
		// filesystem's problem.
		std::string Text;

		// Source state at opening or the most recent successful save.
		std::string SourceBaseline;
		// Whether the source could be read when the baseline was recorded.
		bool SourceBaselineReadable = false;

		// Whether the buffer differs from what the world holds.
		bool Modified = false;
		// Whether its most recent write failed and needs explicit recovery.
		bool SaveFailed = false;

		// Whether something other than this tab, such as a plugin setting
		// `Source`, replaced the program while the buffer held unsaved edits.
		// The edits are kept and `OutsidePath`/`OutsideText` hold the new
		// program until the author picks one.
		bool ChangedOutside = false;
		// The program the world now holds, while `ChangedOutside`.
		engine::core::Name OutsidePath;
		// Its text.
		std::string OutsideText;
		// The source cache state last compared, so an unchanged world costs two
		// integer compares per tab per frame rather than a read.
		uint64_t SeenCacheIdentity = 0;
		// The cache write count last compared.
		uint64_t SeenCacheRevision = 0;

		// The optional live file bridge to a desktop source editor.
		ExternalDocument External;
		// The next monotonic time at which the staged file is inspected.
		double ExternalCheckAt = 0.0;

		// The caret, and the completion this tab has been asked to apply.
		//
		// **Per tab rather than per panel**, because the caret is a property of
		// the text: one shared between tabs would jump every time somebody
		// switched file, and the popup would open beside the wrong line.
		//
		// @since v0.14
		CodeEdit Edit;

		// What the live check found in `LintedText`, which the code field
		// underlines and the gutter marks. Rechecked a moment after typing
		// stops rather than on every keystroke.
		std::vector<engine::script::SourceDiagnostic> Lint;
		// The text `Lint` describes.
		std::string LintedText;
		// When the next live check may run, on the editor clock.
		double LintDue = 0.0;

		// The last non-executing Luau check for this document. It remains with the
		// tab while another document is in front, rather than becoming output for
		// whichever script happens to be selected next.
		std::string Diagnostics;
		// Whether checked.
		bool Checked = false;
	};

	// What the Find panel was asked for.
	//
	// **Every field is optional and they are combined with "and".** An empty
	// field does not filter, which is what makes "every Part" and "anything with
	// Transparency above zero" the same control rather than two modes.
	//
	// @since v0.10
	struct FindQuery {
		// An `IsA` filter, not an exact class name - "BasePart" finds every
		// part. Empty matches every class.
		std::string Class;

		// A substring of the instance's name. Empty matches every name.
		std::string Name;

		// A substring of a property's name. Empty means "any property", which
		// only matters when `Value` is filled in.
		std::string Property;

		// What the property's value must contain, or equal when `Exact`.
		std::string Value;

		// Whether `Value` is compared through the property's own type rather
		// than through its rendered text. See `Editor::InstanceMatches`.
		bool Exact = false;
	};

	// One instance the query matched.
	//
	// Names are copied rather than held as handles because the panel draws them
	// outside `Universe::Enter`, where the store that owns them is not reachable.
	//
	// @since v0.10
	struct FindResult {
		// Which world it is in.
		WorldId World;

		// The instance itself, for selecting it.
		Entity Instance;

		// Its name at the moment of the walk.
		std::string Name;

		// Its class's name.
		std::string Class;

		// The property and value that matched, for the row. Empty when the
		// query had no property or value in it.
		std::string Matched;
	};

	// Whether one instance satisfies a query, and what matched.
	//
	// **A free function rather than a method, so a test can reach it.** The
	// predicate is the half of Find that can be silently wrong - a filter that
	// quietly matches nothing looks exactly like a scene that contains nothing -
	// and everything else about the panel needs a window, a device and an imgui
	// frame. `Operators.hpp` records what it costs when the testable half is
	// only reachable through an `Editor`.
	//
	// @param store    The world the instance is in.
	// @param instance The instance to test.
	// @param query    What was asked for.
	// @param matched  Filled with the property and value that matched, for the
	//                 result row. Cleared when the query named neither.
	// @return `true` when it satisfies every filled-in field of the query.
	bool MatchesQuery(
		const engine::ecs::Store &store, Entity instance, const FindQuery &query, std::string &matched
	);

	// Which side of a comparison a line came from.
	//
	// @since v0.10
	enum class DiffKind : uint8_t {
		// In both, unchanged.
		Same,

		// In the live game and not in the file.
		Added,

		// In the file and not in the live game.
		Removed,
	};

	// One line of a comparison.
	//
	// @since v0.10
	struct DiffLine {
		// Which side it came from.
		DiffKind Kind = DiffKind::Same;

		// The line itself, without its newline.
		std::string Text;
	};

	// One save recorded by the Changes panel.
	//
	// The two documents are the exact bytes before and after the successful
	// save. `Source` is where the record was discovered and is not serialized.
	//
	// @since v0.20
	struct SavedChange {
		// Timestamp, documents on either side, and the originating game file.
		//@{
		std::string SavedAt;
		std::string Before;
		std::string After;
		std::filesystem::path Source;
		//@}
	};

	// Serializes one saved change as the sidecar XML format.
	//
	// @param change The record to serialize.
	// @return A complete XML document.
	std::string SavedChangeXml(const SavedChange &change);

	// Parses one saved change sidecar.
	//
	// @param text  The complete XML document.
	// @param out   Filled only on success.
	// @param error Filled with a stable reason on failure, when supplied.
	// @return Whether the document was valid.
	bool ParseSavedChangeXml(std::string_view text, SavedChange &out, std::string *error = nullptr);

	// Where timestamped change records for a game are stored.
	//
	// @param game The game file.
	// @return A directory beside the game, scoped by its filename.
	std::filesystem::path SavedChangesDirectory(const std::filesystem::path &game);

	// Compares two documents line by line.
	//
	// **A free function with its own suite**, because a comparator that reports
	// no changes looks exactly like a clean tree and nothing about the panel
	// would say which it was.
	//
	// Common prefix and suffix are trimmed first - two saves of one game are
	// almost identical - and the differing middle is aligned by longest common
	// subsequence. Past `DIFF_CELL_LIMIT` cells the alignment is abandoned and
	// the whole middle is reported as removed-then-added, which is still true
	// and much coarser.
	//
	// @param before The document to compare against, normally the file on disk.
	// @param after  The document as it stands now.
	// @param coarse Set when the alignment was abandoned. Optional.
	// @return One entry per line of the comparison, in order.
	std::vector<DiffLine> DiffText(std::string_view before, std::string_view after, bool *coarse = nullptr);

	// The largest alignment table `DiffText` will build.
	//
	// The table is O(n·m) and this is a bound on the work, not on the answer -
	// past it the diff degrades rather than failing, and says so.
	inline constexpr size_t DIFF_CELL_LIMIT = 4u * 1000u * 1000u;

	// The top menu bar's dropdowns, left to right.
	inline constexpr const char *TOPBAR_MENUS[] = {
		"File",
		"Edit",
		"Insert",
		"World",
		"View",
		"Windows",
		"Profilers",
		"UI",
		"Plugins",
		"Emulation",
		"Demos",
		"Run",
		"Sync",
		"Team Create",
	};

	// One first-order row of a top-bar dropdown. `Editor::TopbarItems` lists
	// every row in drawing order, which is what the bar draws and what a key
	// binding or palette entry can be generated from.
	//
	// A row is a toggle when `Toggle` is set, an operator when `Command` is, a
	// call when `Run` is. A row with `Draw` is a list or a submenu drawn by
	// that function and has nothing to bind.
	struct TopbarItem {
		// The dropdown, one of `TOPBAR_MENUS`.
		const char *Menu = "";
		std::string Label{};
		// The `SeparatorText` heading above the row; drawn where it changes.
		const char *Section = "";
		// A plain separator above the row.
		bool Divider = false;
		// Shortcut text shown beside a toggle or call row. Operator rows show
		// their binding from `Keybinds`.
		const char *Shortcut = nullptr;
		// Hover text, shown on enabled and greyed rows alike.
		const char *Hint = "";
		bool *Toggle = nullptr;
		std::optional<Action> Command{};
		std::function<void()> Run{};
		// The check mark of an operator or call row.
		bool Checked = false;
		std::function<void()> Draw{};
		// Greys a toggle or call row. Operator rows ask `Operators` instead.
		bool Enabled = true;
	};

	// The window, the renderer, the interface and the game.
	//
	// @hidecollaborationgraph
	// @since v0.7
	class Editor {
	  public:
		Editor();
		~Editor();

		Editor(const Editor &) = delete;
		Editor &operator=(const Editor &) = delete;

		// Opens the window, starts the renderer and the interface, and either
		// loads `options.Game` or starts a new one.
		//
		// @param options Parsed command line. Copied, not referenced.
		// @return `false` when SDL, the window, the renderer or the interface
		//         would not start. The reason is logged.
		bool Initialise(const Options &options);

		// Tears everything down, in the reverse of the order it came up.
		// A request inside an editor callback stops the loop and is drained when
		// Run returns, or by a later safe call to Shutdown.
		void Shutdown();

		// Runs until the window is closed or the frame budget is spent.
		//
		// @return The process exit code.
		int Run();

	  private:
		friend struct ComponentPanelProbe;
		friend struct PhysicsPanelProbe;
		friend struct DeviceMonitorProbe;
		friend struct ContentProcessingProbe;
		friend struct SurfaceMaskProbe;
		friend struct InputActionsProbe;
		friend struct EditorState;
		friend struct UiAuthoringProbe;
		friend struct ToolsProbe;
		friend struct ViewportCameraProbe;
		friend struct MaterialPreviewProbe;
		friend struct RecoveryProbe;
		friend struct VegetationPanelProbe;
		friend struct StrandEditorProbe;
		friend struct BiomeEditorProbe;
		friend struct PlanetPanelProbe;
		friend struct StreamingPanelProbe;
		friend struct FactoryPluginProbe;
		friend struct RobloxImportProbe;
		friend struct ViewportGuiControlsProbe;
		friend struct ThumbnailProbe;
		friend struct WebDashboardProbe;

		// --- the frame ------------------------------------------------------

		// Which frame `--capture` is taken on. See the body.
		//
		// @return The frame number to request a capture on.
		int64_t CaptureAtFrame() const;

		// Handles an event taken by the bounded idle wait before draining the rest
		// of SDL's queue, preserving native event order.
		void PumpEvents(const SDL_Event *first = nullptr);
		void Simulate(float frameSeconds);
		// Advances the preview play heads of tracks in worlds that are not
		// running, by the frame time, so an edited rig previews its clip. The
		// stored tracks keep their authored values. Called by `Simulate`.
		void PreviewEditAnimations(float frameSeconds);
		// Runs `present` with each edit world's preview play heads installed as
		// a `scene::AnimationPreview`, and removes them after. The previewed
		// pose reaches the picture through that resource and never a `Bone` row.
		// A world with no preview is presented as it is.
		void
		PresentWithAnimationPreview(std::span<const WorldId> worlds, const std::function<void()> &present);
		void Present(float frameSeconds);

		// The frame rate, and where the frame went.
		//
		// **Ordinary panels rather than the client's overlay.**
		// `render::DrawDebugPanels` writes into a `render::OverlayImage`, which
		// the dockspace is drawn over - so panels written there are painted
		// out by imgui every frame. They read the same `core::FrameGraph` the
		// client's overlay does; only the drawing differs.
		void DrawStatistics();
		// "CPU FrameGraph": CPU wall time per span.
		void DrawFrameGraph();
		// "GPU FrameGraph": device time per pass, from `core::GpuFrameGraph`.
		void DrawGpuFrameGraph();
		// The body both frame graph panels share; `gpu` picks the source.
		void DrawFrameGraphPanel(bool gpu);
		// Q, E and F1 for the frame graph panel that has the keyboard. Call
		// inside its window.
		void FrameGraphKeys(bool gpu);
		// Shows `mode`, from the frames already kept while the panel is paused.
		void SetFrameGraphMode(bool gpu, DiagnosticAggregation mode);
		// Keeps this frame's system times and counters for the frame report.
		void SampleFrameRows();
		// Saves raw, q50, q90 and max over the last ten frames of both graphs.
		void SaveFrameReport();
		void DrawProfileCategories(bool gpu);
		// "GPU Traffic": bytes up and down and CPU waits per frame, by source,
		// from `core::GpuTraffic`.
		void DrawGpuTraffic();
		// "Updates": what was updated in each frame, by place, from
		// `core::DeltaProfile`. See `UpdatesPanel.hpp`.
		void DrawUpdates();
		// "CPU Memory Graph" and "GPU Memory Graph": who holds how much, by system. See
		// `engine/ui/MemoryGraphPanel.hpp`.
		//@{
		void DrawMemoryGraph(bool gpu);
		// Takes the readings they are due, after the frame.
		void SampleMemoryGraphs();
		// What the CPU Memory Graph shows that no heap tag tells.
		void AddCpuMemory(std::vector<engine::core::MemoryRow> &rows);
		// Hands the dashboard in the browser the worlds, the links and the memory.
		void SampleDashboard();
		// Opens the dashboard on a loopback port, 0 for any free one.
		//
		// @return False when the port is taken. The panel then says so.
		bool StartDashboard(uint16_t port);
		// The "Web Dashboard" panel: starts and stops the page, and says where it is.
		void DrawDashboard();
		//@}

		// Draws the "CPU Heap" panel. Coarse: process resident bytes and each
		// world's ECS storage, in any build. Precise: the allocator tag tree,
		// which needs the allocator hooks of a dev build. Returns immediately
		// when the panel is closed.
		//
		// @since v0.18
		void DrawHeap();

		// Draws the "GPU Heap" panel. Coarse: buffer, transfer and texture bytes
		// and counts over time. Precise: live GPU bytes per CPU heap tag open at
		// creation, which needs a dev build to name anything but the root.
		//
		// @since v0.26
		void DrawGpuHeap();

		// Takes the heap panels' one-second readings while they are enabled.
		void SampleHeaps();

		// Records the frame time and turns span collection on or off.
		//
		// @param frameSeconds The frame just measured.
		void SampleFrame(float frameSeconds);

		// The half of a frame that is the world rather than the editor.
		//
		// Split out when headless arrived: a run with no window still presents
		// its worlds, collects their draw lists and renders them into a target
		// - it just has no panels to draw over the top.
		void PresentWorld(float frameSeconds);

		// Fills `Candidates` with the open panels that have a picture to draw.
		void GatherOpenPanels();

		// Records one scheduler-selected panel. Its identity is an input so focus
		// changes cannot redirect the camera or output target it owns.
		void PresentViewport(size_t viewport, float frameSeconds);

		// --- the interface ---------------------------------------------------

		void DrawInterface();
		void DrawMenuBar();
		void DrawToolbar();
		// The world, as one viewport sees it.
		//
		// @param index 0 is the main viewport, 1 the second.
		void DrawViewport(size_t index);
		void DrawExplorer();
		void DrawWorlds();

		// What is running in this process: the server, and each client admitted
		// to it. See `src/Instances.cpp` for why a run is listed apart from the
		// scenes it runs.
		void DrawLiveInstances();

		// Puts a world on screen and brings that panel forward.
		//
		// **The way back to a view, which is what this is for.** A panel already
		// showing the world is focused rather than duplicated; the main one is
		// reopened when it is the panel that would show it; otherwise a free
		// extra is pinned to it and a new one is made if there is none.
		//
		// @param world The scene or client view to show.
		// @return The panel index, or `NO_VIEWPORT` when there is no such world.
		size_t ShowWorldInViewport(WorldId world);

		// Decides which viewport the toolbar reports on, once per frame.
		//
		// **Called after every viewport has drawn, from `DrawInterface`.** Focus
		// cannot be resolved inside a panel: `SetWindowFocus` lands at the end
		// of a frame, so a panel drawn later still sees the old focused window
		// and overwrites whatever an earlier one concluded. See
		// `FocusedViewport`.
		void ResolveFocusedViewport();
		void DrawProperties();
		void DrawUiAuthoring();
		void DrawUiAuthoringFiles();
		void DrawShaderCapabilities(
			Entity shader, const engine::scene::ShaderSource &source, engine::core::Name name
		);
		void DrawComponents();
		void DrawUniverseProperties();

		// The settings of one world, when its row in the explorer is selected.
		//
		// **The panel the three tick rates never had.** They reach an `.agame`
		// file and a server command line, and until this they reached no editor
		// at all - so a world could be tuned everywhere except in the program
		// somebody builds it in, which is the gap `ROADMAP.md` recorded when
		// `PhysicsTickRate` landed.
		//
		// @param world The world whose row was clicked.
		void DrawWorldProperties(WorldId world);
		void DrawScripts();

		// Opens a closable Studio panel. Every panel with a close button opens
		// through this so the dock tab menu can close it by window name.
		//
		// @param name The ImGui window name, `###` identity included.
		// @param open The panel's shown flag, cleared when the menu closed it.
		// @param flags ImGuiWindowFlags for the window.
		// @return What ImGui::Begin returned; ImGui::End is still owed either way.
		bool BeginPanel(const char *name, bool *open, int flags = 0);

		// True once for a window the dock tab menu asked to close.
		bool TakePanelClose(const char *name);

		// The right-click menu on a docked tab: close the tabs left or right of
		// it, every tab, or every script, all within that one dock node.
		void DrawDockTabMenu();

		// Edits copied MemoryStore and DataStore values through the universe's
		// driver-side administration surface.
		void DrawDatasets();

		// The breakpoint column beside a script's text.
		//
		// **A sibling of the code rather than part of it**, because
		// `CodeField` is an `InputTextMultiline` and owns its own scrolling
		// child - so the column is drawn next to it and told where that child
		// has scrolled to.
		//
		// @param tab     The script being edited.
		// @param fieldId The multiline field's hierarchical imgui id.
		// @return How wide the column drew, so the caller can lay out beside it.
		float DrawScriptGutter(const OpenScript &tab, unsigned int fieldId);

		// The minimap column on the code field's right.
		//
		// A shrunken impression of the whole file - stripes per text run, not
		// tiny glyphs - with the visible region marked, and a click or drag
		// scrolls the code there. The gutter's sibling in every discipline:
		// its own child window, the same multiline child id with the same
		// benign fallback, and one `InvisibleButton` so imgui owns the
		// hit-testing.
		//
		// @param tab     The script being edited.
		// @param width   How wide to draw, already scaled.
		// @param fieldId The multiline field's hierarchical imgui id.
		// @since v0.17
		void DrawScriptMinimap(const OpenScript &tab, float width, unsigned int fieldId);

		// The tooltip for whatever word the mouse is resting on.
		//
		// The inverse of the completion popup's caret arithmetic: the popup
		// turns a byte into a cell into pixels, this turns the mouse's pixels
		// into a cell into a byte, and `CodeMetrics.hpp` keeps the two
		// mappings honest about tabs. What it says comes from
		// `HoverText` - the same language-aware surface the completion uses -
		// and nothing appears over empty space, inside strings or comments,
		// or while the completion popup is up.
		//
		// @param tab      The script being edited.
		// @param fieldMin The code field's top-left, in screen space.
		// @param hovered  Whether the field reported a rested hover this
		//                 frame, read by the caller right after the field so
		//                 imgui's hover delay owns the timing.
		// @param fieldId  The multiline field's hierarchical imgui id.
		// @since v0.17
		void DrawScriptHover(OpenScript &tab, ImVec2 fieldMin, bool hovered, unsigned int fieldId);

		// Rebuilds the completion list when there is a reason to.
		//
		// **Only when the caret moved, the text changed, or somebody asked.**
		// Completing against a class table of eighty classes is a few thousand
		// comparisons; doing it every frame would spend them to produce the
		// list that is already on screen.
		//
		// @param tab         The script being edited.
		// @param textChanged Whether the field reported an edit this frame.
		// @param asked       Whether Ctrl+Space was pressed.
		// @since v0.14
		void UpdateScriptCompletion(OpenScript &tab, bool textChanged, bool asked);

		// The popup itself, drawn beside the caret.
		//
		// **A child window rather than `BeginPopup`.** A popup takes keyboard
		// focus when it opens, which would stop the text field being typed in -
		// so this draws over the panel and never becomes the active item.
		//
		// @param tab      The script being edited.
		// @param fieldMin The code field's top-left, in screen space.
		// @param popupId  The id the navigation keys are owned by.
		// @param fieldId  The multiline field's hierarchical imgui id.
		// @since v0.14
		void
		DrawScriptCompletion(OpenScript &tab, ImVec2 fieldMin, unsigned int popupId, unsigned int fieldId);

		// The names of the instances beside a script in its tree.
		//
		// The one thing an external language server cannot know, which is why it
		// is worth the walk: `script.Parent.` in the editor can name what is
		// actually there.
		//
		// @param tab The script being edited.
		// @return The sibling names, plus the world's roots.
		// @since v0.14
		std::vector<std::string> ScriptSiblings(const OpenScript &tab);

		// The script's world as completion nodes, for resolving
		// `script.Parent.Door` and `workspace:WaitForChild("Map")` by name.
		// Breadth-first from the roots and capped, so a huge world costs a
		// bounded walk per query.
		//
		// @param tab        The script being edited.
		// @param scriptNode Set to the script's own node, or -1.
		// @return The nodes, parents before children.
		// @since v0.26
		std::vector<CompletionNode> ScriptTree(const OpenScript &tab, int &scriptNode);

		// The signature hint above the caret while a call's arguments are
		// typed: the callee's parameters with the current one highlighted.
		//
		// @param tab      The script being edited.
		// @param fieldMin The code field's top-left, in screen space.
		// @param fieldId  The multiline field's hierarchical imgui id.
		// @since v0.26
		void DrawScriptSignature(OpenScript &tab, ImVec2 fieldMin, unsigned int fieldId);

		// The breakpoint on a line of a script, or null.
		//
		// @param path The script's source path.
		// @param line The 1-based line.
		// @return The breakpoint, or null when there is none.
		const engine::script::Breakpoint *BreakpointAt(engine::core::Name path, int line) const;

		// Adds a breakpoint to a line, or takes the one there away, and says so
		// when the script cannot carry one. See `studio::ToggleBreakpoint`.
		//
		// @param path The script's source path.
		// @param line The 1-based line.
		void ToggleBreakpoint(engine::core::Name path, int line);

		// The editor's breakpoints, every live run's debugger and the ended ones
		// still kept. Every edit goes through here, so the list that survives a
		// Stop and the copies the runs hold stay in step.
		//
		// @since v0.28
		engine::script::BreakpointHost &BreakpointsHost() const;

		// Keeps what a run's debugger saw, because the run is about to end.
		void KeepHistory(WorldId world, engine::script::Runtime *runtime);

		// Opens the script a chunk name belongs to at a line. Says so when no
		// open world holds it.
		//
		// @param source The chunk name, without a role suffix.
		// @since v0.28
		void RevealSource(const std::string &source, int line);

		// What a right click on a line number offers: what its breakpoint does,
		// the ends of a span, and its history.
		//
		// @since v0.28
		void DrawGutterMenu(const std::string &source, int line);

		// Opens the Breakpoint History panel on one place, or on a whole script
		// when `line` is zero.
		//
		// @since v0.28
		void ShowHistoryOf(const std::string &source, int line = 0, int endLine = 0);
		void DrawOutput();

		// Whether a line is inside the output's selected span.
		//
		// @param serial The line's serial.
		// @return Whether it is selected.
		// @since v0.13
		bool OutputSelected(uint64_t serial) const;

		// Puts the selected lines on the clipboard, oldest first.
		//
		// **Only the lines the filter is showing.** A copy that included
		// hidden lines would hand somebody text they cannot see on screen, and
		// the reason they filtered was to be rid of it.
		//
		// @return How many lines were copied.
		// @since v0.13
		size_t CopyOutputSelection();

		// The zoom control a text panel puts beside what it scales.
		//
		// **Written once because two panels have it**, and a second copy of
		// the step and the clamp would be two panels that disagree about what
		// a zoom level is the first time either is tuned.
		//
		// Draws the percentage and the three buttons, and applies Ctrl+wheel
		// and Ctrl+= / Ctrl+- for the window it is called in. The keys are
		// guarded on the window being focused so that zooming one panel does
		// not zoom another.
		//
		// @param zoom What to adjust. Clamped in place.
		// @param what What the tooltip calls the thing being zoomed.
		// @since v0.13
		void DrawZoomControl(float &zoom, const char *what);

		// Moves whichever viewport shows `world` so that `instance` fills it.
		//
		// **The orientation is kept and only the position moves**, which is what
		// every editor's "frame selection" does and is the behaviour that does
		// not surprise: an author who has lined a shot up and then asks to see a
		// part closer wants it centred from where they are standing, not a new
		// angle chosen for them.
		//
		// The distance comes from the instance's own `scene::Bounds` and the
		// viewport's field of view, so a baseplate and a stud both end up
		// filling about the same fraction of the frame.
		//
		// @param world    The world the instance is in.
		// @param instance What to frame. Needs a `scene::Transform`; anything
		//        else is refused, because there is nowhere to point at.
		void ZoomViewportTo(WorldId world, Entity instance);

		// Puts whichever viewport shows `world` at a distance where a sphere of
		// `radius` about `centre` fills the frame, keeping the orientation.
		// Returns false if no open viewport displays the world.
		bool FrameViewportOn(
			WorldId world, const engine::core::Vector3 &centre, float radius, bool stopFollowing = false
		);

		// The viewport that shows `world` through a camera the editor may move: the
		// focused one first, then the main one. Nothing when none does.
		std::optional<size_t> PanelToFrame(WorldId world, bool stopFollowing);

		// Frames everything drawable in `world`, or stands where a player starts when
		// the world's own fog would hide it from there, or when it draws no part.
		//
		// **Because a scene is not obliged to build at the origin, and one does
		// not.** `Magic.luau` searches its height field for dry ground and puts
		// its arena wherever it finds some - on the shipped seed that is 2,345
		// studs west and 634 north, at a surface height of about 48. A fresh
		// editor camera starts at (18, 14, 18), so the world opened two and a
		// third kilometres away *and* below the terrain: a completely black
		// viewport, with nothing wrong in the scene, the renderer or the mount.
		// Every other example happens to build at the origin, which is why this
		// went unnoticed rather than why it was fine.
		//
		// @param world The world to look at.
		// @return False when nothing is drawable yet or no viewport shows the world.
		bool FrameWorldContents(WorldId world);

		// Worlds added from an example that have not been framed yet.
		//
		// **A queue rather than a call, because the content does not exist
		// when the world is made.** `InstallExampleScript` puts a `Script` in
		// the tree and nothing else; the parts appear when Play runs it, which
		// is some number of frames later and may be never. So the world is
		// remembered and framed on the first present where it has anything
		// drawable in it, once.
		std::vector<WorldId> PendingFrame;

	  public:
		// One row of the catalogue a new game's worlds are chosen from.
		//
		// **Public because the catalogue is a free function**, which is what
		// keeps a table of thirteen rows out of a header nine thousand lines
		// long. Nothing outside `Editor.cpp` and the Preferences page reads it.
		struct DefaultWorldEntry {
			// What lands in `studio.json`. Never changed once shipped - see the
			// catalogue's own comment.
			std::string_view Key;

			// The world's name in the universe, and the row's label.
			std::string_view World;

			// The example scripts installed into it. `Second` is empty for the
			// worlds that need only one.
			//@{
			std::string_view First;
			std::string_view Second;
			//@}

			// Why it is worth opening with. Shown as the row's tooltip.
			std::string_view Note;

			// Whether a fresh install starts with it ticked.
			bool OnByDefault = false;
		};

	  private:
		// Whether `key` is in the set a new game opens with.
		bool DefaultWorldEnabled(std::string_view key) const;

		// Ticks or unticks one row, and remembers that somebody chose.
		void SetDefaultWorldEnabled(std::string_view key, bool enabled);

		// The Preferences page listing the catalogue.
		void DrawDefaultWorldSettings();

		// The Preferences page for how this process spends its cores.
		void DrawComputeSettings();

		// The docked setup panel for durable script data.
		void DrawDataStores();

		// The active world's collision groups, surfaces and contact rules.
		void DrawPhysicsSettings();

		// The localization table of the active world, as messages by locales.
		void DrawLocalizationTables();

		// The surface masks of the focused viewport's world, and what the brush
		// that paints them does.
		void DrawSurfaceMasks();

		// The input action maps of the active world, and the actions of the world that is
		// being played.
		void DrawInputActions();

		// The events of the selected `VisualEffect` against time.
		void DrawEffectTimelinePanel();
		// The same panel while it shows a graph: the canvas, and what was done on it.
		void DrawEffectGraphPanel(
			const EffectTimelineView &view, EffectGraphView web, engine::ecs::Entity selected, bool editable
		);

		// The active world's streaming cells: their table, counters, checks, the
		// edits to declarations and a budget from a recorded path.
		void DrawWorldStreaming();

		// Draws what every world of a play has streamed in, or the open world while
		// nothing plays, and the content still on its way.
		void DrawStreamingActivity();
		// The brush that plants a `FoliageField`.
		void DrawFoliagePanel();
		// Shows the brush under the pointer and makes the stroke it is dragged.
		void PaintFoliage(size_t viewport, const PanelProjection &panel);
		// Ends the stroke that is held, as one undo step.
		void FinishFoliageStroke();
		// The brush that shapes and paints smooth ground, on the same terms.
		//@{
		void DrawTerrainPanel();
		void SculptTerrain(size_t viewport, const PanelProjection &panel);
		void FinishTerrainStroke();
		//@}
		// Goes on with the proxy bake the streaming panel started.
		void StepStreamingProxies();
		// Goes on with the light probe bake in the view just drawn of `world`, and puts a picture
		// that is done in the world.
		void StepLightProbes(engine::world::WorldId world, const engine::render::View &view);
		// The Properties panel's rows for a `LightProbeVolume`. Called inside the world.
		void DrawLightProbeBake(const engine::ecs::Store &store, engine::ecs::Entity volume);
		// The active world's virtual devices: status, counters and the values of one.
		void DrawVirtualDevices();
		// The active world's vegetation layers, the species they grow and an editor
		// for one of them, with a picture of the plant.
		void DrawVegetation();
		// The edited plant's picture and what chooses the individual in it.
		void DrawVegetationPlant(const engine::vegetation::SpeciesRecipe &recipe, float season);
		// Maps of one layer's climate around the camera.
		void DrawVegetationClimate(
			const engine::vegetation::VegetationLayer &layer, const engine::world::WorldPoint &eye
		);
		// Renders the edited plant into the preview slot and captures it.
		bool RenderVegetationPreviewSlot();
		// Who types a shader or opens a panel sees what was there until the new one is compiled,
		// and the editor goes on. A picture somebody asked for waits for its shaders.
		engine::render::ShaderEdits ShaderEditsNow() const;
		// The window that shapes a coat of strands: `src/StrandEditor.hpp`.
		void DrawStrandEditor();
		// Shows it and brings it to the front.
		void OpenStrandEditor();
		// Renders its picture into the preview slot and captures it.
		bool RenderStrandPreviewSlot();
		// The same for the window that mixes biomes: `src/BiomeEditor.hpp`.
		//@{
		void DrawBiomeEditor();
		void OpenBiomeEditor();
		bool RenderBiomePreviewSlot();
		//@}
		// The window that bakes planets: `src/PlanetPanel.hpp`. `PumpPlanets` moves its work on
		// each frame, drawn or not, and `LandPlanet` puts a bake that is done on its planet.
		//@{
		void DrawPlanetPanel();
		void OpenPlanetPanel();
		void PumpPlanets();
		void PumpLocalPlanetMaps();
		void LandPlanet();
		//@}
		// Gives a planet's map to every open world and those to come, or takes it away with null.
		void
		KeepPlanetMap(engine::core::Name content, const std::shared_ptr<const engine::scene::PlanetMap> &map);
		// Chooses the focused viewport's preview locale from `locales` or by name.
		// Answers whether it changed.
		bool DrawLocalePicker(const char *label, const std::vector<std::string> &locales);
		// Every locale a world has text in, and the default when it has none.
		std::vector<std::string> PreviewLocales(WorldId world);

		// The controls inside the DataStores panel.
		void DrawDataStoreSettings();

		// Switches the local provider to the current preferences. Any active
		// provider is flushed before its path changes.
		bool ConfigureDataStore(bool flushActive = true);

		// Writes the durable store when its copied image changed.
		bool FlushDataStore();

		// The configured root, resolving an empty preference under ConfigRoot.
		std::filesystem::path DataStoreRoot() const;

		// Applies Ctrl+wheel to a zoom, for the item just drawn.
		//
		// Separate from the control because the wheel belongs over the *text*
		// and the buttons belong in the toolbar, and putting both in one call
		// would tie where a panel shows the control to where it reads the
		// wheel.
		//
		// @param zoom What to adjust. Clamped in place.
		// @since v0.13
		void ApplyZoomWheel(float &zoom);

		// The editor's own settings, in pages.
		//
		// **A panel rather than a modal**, because choosing a theme means
		// looking at the editor while it changes - and a modal is a rectangle
		// over the thing being judged.
		void DrawSettings();

		// The theme picker and the interface scale.
		void DrawAppearanceSettings();

		// Code-field appearance and the selected external source editor.
		void DrawScriptEditorSettings();

		// The seven colours, chosen over whichever palette is selected.
		//
		// @since v0.13
		void DrawThemeColours();

		// The same seven, for one panel rather than for the editor.
		//
		// @since v0.13
		void DrawPanelColours();

		// The Preferences page that is not about looks: the world lifecycle
		// and how frames are paced.
		void DrawGeneralSettings();

		// The searchable list of what every key does, and where they are
		// changed. See `studio::Keybinds` - this page edits that table
		// directly, so it cannot drift from what the keys actually do.
		void DrawKeybindSettings();

		// Feeds the keys held to the Keybinds page's capture once all panels
		// have settled their focus, and binds them when they settle.
		void FinishKeybindCapture(bool modalAtFrameStart);

		// The Preferences page that decides what Discord says this editor is
		// doing.
		//
		// **Most of the page is the preview.** Discord does not draw a person
		// their own card or their own buttons, so without something that
		// renders what the templates produce, the only way to find out what
		// friends are seeing is to ask one.
		//
		// @since v0.17
		void DrawDiscordSettings();

		// The CDN panel that says where content comes from.
		//
		// A reorderable list, because the order *is* the policy: a delivery
		// client walks it and stops at the first source that answers, so "local
		// cache first, then the origin next door" is what the list says rather
		// than something the engine decides.
		void DrawCdn();
		void DrawContentSettings();

		void DrawStatusBar();
		void DrawDialogs();
		void DrawClientSettings();

	  public:
		// Every first-order row of the top menu bar, in drawing order. The
		// Window and Profilers dropdowns are the way back to any panel somebody
		// closed, since every panel is closable.
		//
		// @param menu One dropdown from `TOPBAR_MENUS`, or empty for every one.
		// @return The rows, built now: toggles and checks reflect this frame.
		std::vector<TopbarItem> TopbarItems(std::string_view menu = {});

	  private:
		// Draws one dropdown's rows from `TopbarItems`, inside its `BeginMenu`.
		void DrawTopbarMenu(std::string_view menu);
		// File > Open Recent.
		void DrawRecentMenu();
		// View > Collider Shape.
		void DrawColliderShapeMenu();
		// The focused viewport's diagnostics, or the main viewport's.
		ViewportDiagnostics &FocusedDiagnostics();
		// Freezes the focused viewport's virtual camera at its presented pose.
		void LockFocusedVirtualCamera();

		// Gives a free view the lens of the world's own camera. A far plane nobody set
		// there keeps the one `lens` came with, or reaches to the ground's horizon when
		// that is farther, and across space in a world with planets: the class default
		// of 500 m would cut all of them off.
		//@{
		static void TakeWorldLens(const engine::ecs::Store &store, engine::scene::Camera &lens);
		static void
		TakeWorldLens(const engine::ecs::Store &store, Entity camera, engine::scene::Camera &lens);
		//@}

		// The flat view of one panel, and turning it on and off. On keeps what the panel
		// is aimed at in place and at its size, and so does off.
		//@{
		ViewportFlatness &FlatnessOf(size_t viewport);
		void SetViewportFlat(size_t viewport, bool flat);

		// Whether the panel's picture is made by a camera of the world, a client's or a
		// followed one, instead of the panel's own.
		bool BorrowsCamera(size_t viewport);

		// Why the panel cannot be turned, for the hint of a greyed control, or null when it
		// can. A client's view is turned by the game.
		const char *TurnRefusal(size_t viewport);

		// Lays the panel's flat view over the camera its picture is made with. A client's
		// view covers what its own camera covers at its player, so the game's zoom works.
		void FlattenView(size_t viewport, engine::core::CFrame &eye, engine::scene::Camera &lens);

		// Metres ahead of `eye` to the body a client's camera follows, or zero.
		float DistanceToSubject(WorldId world, const engine::core::CFrame &eye) const;
		//@}

		// Looks at what a panel is aimed at from one side, flat.
		void FaceViewport(size_t viewport, ViewportSide side);
		// Opens or closes every panel, extra viewport and running plugin widget.
		void SetEveryPanel(bool open);

		// One panel's open flag, the id `panels.json` stores it under and the
		// name a person reads.
		struct PanelToggle {
			const char *Id;
			const char *Label;
			bool *Open;
		};

		// Every panel's open flag. The one list `SetEveryPanel`, the per-scene
		// memory, the palette and the keybind table walk, so a panel added
		// here is covered by all of them. Viewports other than the main one
		// are not here: they are counted per scene instead.
		std::vector<PanelToggle> PanelToggles();

		// The commands of `PaletteCommands` that are not an `Action`: panel,
		// plugin widget and viewport toggles. Each gets a keybind row.
		std::vector<EditorCommand> ToggleCommands();

		// A hash of what decides which rows `ToggleCommands` lists: the running
		// plugins, their own widgets, and the one menu row that comes and goes.
		// A new condition on a bindable row has to be mixed in here, or its saved
		// key does nothing until something else changes the list.
		uint64_t ToggleCommandShape();

		// Runs the toggle commands whose chord was pressed, and registers a
		// keybind row for each when `ToggleCommandShape` changes. Called from
		// `DrawShortcuts`.
		void RunToggleShortcuts();

		// Opens and closes the panels as Studio last left them, plus those the
		// command line asks for. At startup only: see `OpenPanels`.
		void RestoreOpenPanels();

		// Writes which panels are open now to `panels.json`.
		void SaveOpenPanels();

		// Keyboard shortcuts, read after every panel has drawn.
		//
		// See the body: `io.WantTextInput` is only meaningful once whatever
		// field is going to claim the keyboard has claimed it, which is why this
		// is not part of `DrawMenuBar`.
		// @param modalAtFrameStart Whether a modal held the keyboard before panels
		// drew.
		void DrawShortcuts(bool modalAtFrameStart);

		// Moves the camera back so the selection fills the view.
		//
		// **The aim is kept and only the distance changes.** Swinging the
		// camera round to face the selection as well would move two things at
		// once from one key, and the direction somebody is looking from is
		// usually the direction they meant.
		//
		// Does nothing with an empty selection: there is no honest frame for
		// "everything" that is not just the world bounds, and jumping to those
		// from a stray keypress loses the view somebody had.
		//
		// @param position The camera position to adjust, in place.
		void FocusSelection(engine::core::Vector3 &position, float yaw, float pitch, bool flat);

		// The editor camera, driven from the mouse and the keyboard.
		//
		// Called from inside the imgui frame rather than beside it, because
		// whether a click belongs to the world or to a panel is a question only
		// imgui can answer and only while a frame is open.
		//
		// **Public for `DrivePlayer`'s reason**, and it is the same reason: this
		// is where "which panel does the keyboard belong to" is decided, and
		// deciding it wrong is invisible to every other test in the tree. It
		// reads viewport flags and an imgui context, so a case can set the flags
		// a panel would have had and ask what happened, with no window and no
		// device in the way.
	  public:
		void DriveCamera();

	  private:
		// Feeds a viewport's keys and mouse to the client world it is playing.
		//
		// **A viewport showing a replica with a character in it is a viewport
		// you are playing, not one you are flying**, and that is the whole rule.
		// Both readings of WASD are legitimate and they cannot both have the
		// frame: an author flying through a scene wants the editor camera, and
		// somebody who has just pressed Play wants to walk. The presence of a
		// body settles it - a client view with no character is still a view, and
		// flies.
		//
		// Writes `scene::InputState` into that world, which is where every
		// consumer already reads from: the default `CameraController` and
		// `ControlModule` turn the view and walk the character through
		// `UserInputService`, seeing the same keys a real client's would.
		//
		// **Public, alone among the viewport drivers, because it is the one seam
		// in "press W and the character walks" that a test can reach.** Every
		// other step has one - the codec, `ReadLocalMove`, `ApplyMoveInput`, the
		// physics - and this step had none, so "I click the client viewport and
		// nothing happens" was reproducible only by hand. It needs an imgui
		// context and no window, no device and no frame loop, which is exactly
		// what `studio.playlink` gives it.
		//
		// @param world   The world the viewport is showing.
		// @param pointer Whether this selected panel owns the pointer.
		// @param active  Whether a drag started in it is still held.
		// @param selected Whether this viewport has keyboard and controller input.
		// @param device   The panel's device emulation, or null to leave the
		//                 world's device as it is. An emulated device decides
		//                 which input kinds reach the world and stands the
		//                 author's keys in for a pad or a headset.
		// @return `true` when this took the frame, so the free camera must not.
	  public:
		bool DrivePlayer(
			WorldId world, bool pointer, bool active, bool selected, DeviceEmulation *device = nullptr
		);

		// Runs one frame of the input that scripts of the played world asked for. It
		// goes to the focused panel's world and to nothing of Studio's own.
		void DriveScriptInput();

		// Whether a script holds the pointer of the world this panel plays.
		bool ScriptOwnsPointer(size_t index);

		// The device emulation and GUI preview settings of one viewport panel.
		//
		// @param index Which viewport panel; zero is the main one.
		GuiPreviewSettings &PanelPreview(size_t index);

		// The panel `emulate_touch` plays: the focused one when it shows a joined
		// client, else the first open panel that shows a client on a touch device.
		// With neither it is the focused panel.
		size_t TouchViewport();

	  private:
		// Releases every played world's transient input while a modal owns the
		// editor.
		void ReleaseViewportInput();

		// Runs the pads' motors as the effects of the played world ask.
		void DriveRumble();

		// Adds a client to whatever run the given world belongs to.
		//
		// **What turns Run into Play one player at a time.** A `RunMode::Server`
		// run is a dedicated server with nobody in it; this admits somebody,
		// gives them a character and opens a viewport they can see it from - and
		// a Play run that already has one client gains a second, which is the
		// arrangement that shows a bug two clients disagree about.
		//
		// @param world The world, or a replica of it.
		// @return `true` when a client was added.
		bool SpawnPlayer(WorldId world);

		// Removes a client from whatever run the given world belongs to.
		//
		// **Removes the one the viewport is showing when it is showing one.**
		// Pressing it while looking at a client view means "not this one"; while
		// looking at the server's view it means "one fewer", and the last to
		// arrive is the one that goes.
		//
		// @param world The world, or a replica of it.
		// @return `true` when a client was removed.
		bool RemovePlayer(WorldId world);

		// Puts every Play client on another simulated network, those playing now
		// and those that join later.
		//
		// @since v0.28
		void SimulateNetwork(const engine::net::NetworkProfile &profile);

		// Loses everything between every Play client and its authority for this
		// long. Does nothing to a client on a direct link.
		//
		// @since v0.28
		void InterruptNetwork(double seconds);

		// The client a network tool reads: the one the focused panel shows, or
		// the first there is. Null with nobody playing.
		//
		// @since v0.28
		const PlayLink *InspectedLink();

		// Moves a client view to whichever world its player teleported into.
		//
		// **What makes `TeleportService` work in the studio without a second
		// program.** A teleport destroys the player in the world they left and
		// the destination rebuilds them from the arriving bytes - nothing
		// crosses but a name - so a client view pinned to the world they left is
		// a view of a world they are no longer in. This is the editor noticing
		// and following.
		//
		// **A name is all there is to follow by**, which is not a shortcut: rule
		// 3 says nothing crossing a world boundary is a pointer, so the player
		// in the destination is a *different entity* that happens to be the same
		// person. `PlayLink::PlayerName` is the only thing the two share.
		//
		// Cheap when nothing has moved: one aliveness check per client.
		void FollowTeleports();

		// Whether some client is already living in this player.
		//
		// **What separates an arrival from a namesake.** Every run names its
		// clients the same way, so a universe with a client in each of seven
		// worlds holds seven players called "client 1" - and a teleport followed
		// by name alone lands in whichever world was created first. A player a
		// live link is already using is not somebody who has just arrived.
		//
		// **Matched against each link's own authority world and not its run's**,
		// because a link re-homes on every crossing and its run does not. An
		// `ecs::Entity` means something only inside one store, so testing the
		// wrong world compares handles across a boundary - see the body.
		//
		// @param world  The world to look in.
		// @param player The `Player` instance, in that world.
		// @return `true` when a running link already holds it.
		//
		// **Public for `DrivePlayer`'s reason**, and it is the same reason: what
		// it answers is only wrong once a client has crossed twice, which no
		// test can set up from outside without being able to ask.
	  public:
		bool Claimed(WorldId world, Entity player) const;

	  private:
		// The camera rules, over whichever viewport the pointer is in.
		//
		// **One driver rather than one per panel.** Right-drag to look,
		// middle-drag to pan, wheel to dolly, F to frame - the same in both
		// views, and a second copy is a second place for them to drift apart.
		//
		// **The mouse follows the pointer and the keyboard follows focus**, which
		// is one function and two rules because they are two different questions.
		// Turning a view the pointer is not over would be a camera swinging in a
		// panel somebody is not looking at; refusing to fly a panel that has been
		// clicked into, because the pointer has since moved off it, is the bug
		// this parameter was added for.
		//
		// @param focused Whether this is the panel the keyboard is in. Frees WASD
		//        and F from needing the pointer over the rectangle.
		// @param flatness    How the panel flattens the world. The wheel zooms a flat
		//        one, and its pan and flight follow the size of its picture.
		// @param panelHeight The panel's height in pixels, or zero before it has drawn.
		void DriveCameraFor(
			engine::core::CFrame &frame,
			float &yaw,
			float &pitch,
			float &speed,
			Entity &follow,
			bool hovered,
			bool active,
			bool &panning,
			bool focused,
			ViewportFlatness &flatness,
			float panelHeight
		);

		// The explorer's state for one world: what is open in it, and the tree
		// compiled from it.
		//
		// **Per world, and it has to be.** Expansion used to be one set of
		// entity ids for the whole universe, and an `ecs::Entity` is an index
		// into one store - so entity 7 of World A and entity 7 of World B are
		// the same number. Opening a model in one scene opened whatever
		// happened to be the seventh instance in every other.
		//
		// Expansion is a *state* here rather than the consume-once request it
		// used to be. That changed because the rows are ours now: imgui owned
		// what was open while the panel recursed through `TreeNodeEx`, and a
		// flat list that can be clipped cannot ask imgui which of a thousand
		// rows it is holding open. Still not world state - a set of handles in
		// the editor, exactly as the selection is.
		struct WorldTree {
			WorldId World;

			// Instances the author has opened, by handle. A handle that no
			// longer names anything is harmless: the compile does not find it
			// and it is never asked about again.
			std::vector<Entity> Open;

			// What to draw, and the signature that says whether it is stale.
			HierarchyView View;
		};

		// One world's instances, as a flat clipped list.
		//
		// **Flat rather than recursive, which is what lets it be clipped.**
		// `HierarchyView` has already worked out which rows exist and in what
		// order, so this submits only the ones the scroll position can show -
		// a thousand-instance scene draws the thirty on screen instead of
		// submitting a thousand tree nodes to lay out and throw away.
		//
		// @param store The world, already entered.
		// @param tree  Its explorer state, already rebuilt this frame.
		void DrawInstanceRows(engine::ecs::Store &store, WorldTree &tree);

		// The explorer's per-world state, made on first sight of the world.
		//
		// @param world The world to look up.
		// @return Its record, valid until `Trees` next grows.
		WorldTree &TreeFor(WorldId world);

		// Starts typing a new name over an instance's row in the tree.
		//
		// @param world The world containing the instance.
		// @param instance The instance to rename. Ignored when it is null.
		void BeginRename(WorldId world, Entity instance);

		// Opens the path down to an instance, so the tree can show it.
		//
		// @param world    The world it lives in.
		// @param instance The instance to make reachable.
		void OpenPathTo(WorldId world, Entity instance);

		// Selects every row between two instances, as shift-click means.
		//
		// **Over the drawn order, not over the tree.** A range in a tree view
		// is what the eye sees between two rows, which is the flattened order
		// with the closed subtrees left out - so it is `HierarchyView`'s row
		// indices and not an ancestor walk.
		//
		// @param world  The world both rows are in.
		// @param view   The compiled tree they were drawn from.
		// @param anchor Where the range starts, from the last plain click.
		// @param to     Where it ends, being the row just clicked.
		// @param add    Whether to keep what was already selected.
		void SelectRange(WorldId world, const HierarchyView &view, Entity anchor, Entity to, bool add);

		// The right-click menu shared by the tree and the Insert menu.
		//
		// One function, because two menus offering different subsets of the
		// same actions is how "Duplicate is on one of them" happens.
		void DrawInstanceActions(engine::ecs::Store &store, WorldId world, Entity instance);

		// The searchable Insert Object submenu, for every menu that offers one.
		//
		// **Takes no `Store`, which is what lets a world's menu have one.** An
		// instance's menu is drawn from inside `Universe::Enter`; a world's row
		// and the universe root are drawn from outside it. A helper that needed
		// a store could only serve the first, and that asymmetry is exactly why
		// Insert Object used to be missing from the other two.
		//
		// @param id     Distinguishes this menu's search box from the others.
		// @param world  The world the new instance goes into.
		// @param parent What to parent it to, or a null entity for a root.
		void DrawInsertMenu(const char *id, WorldId world, Entity parent);

		// The searchable class list. Returns the class chosen, or an invalid id.
		engine::ecs::ClassId DrawClassPicker(const char *id);

		// The menu one row of the Worlds panel offers.
		//
		// @param world The scene the menu was opened on.
		void DrawWorldActions(WorldId world);

		// Applies what the Worlds panel queued, from outside `Universe::Enter`.
		void ApplyPendingWorldActions();

		// Applies queued transport requests after callback and world scopes finish.
		void ApplyPendingRunActions();

		// The world with this slot index, or an invalid handle.
		//
		// **A `WorldId` cannot be rebuilt from an index alone** - the handle
		// carries more than the slot, and `Universe::Adopt` reuses slots - so
		// the drag payload carries the index and this resolves it against the
		// live list rather than reconstructing one.
		//
		// @param index The slot a drag payload carried.
		// @return The handle, or an invalid one when no world holds that slot.
		WorldId WorldFor(uint32_t index) const;

		// Moves an instance and its subtree into another world.
		//
		// **Written out and rebuilt, because a handle does not cross.** The
		// subtree goes through `game::WriteInstanceDocument`, is read into the
		// destination and is destroyed in the source - so what survives is
		// exactly what a save file preserves, and a property pointing at
		// something left behind comes back at its default with a warning.
		//
		// @param source   The world it is in.
		// @param instance The subtree's root.
		// @param target   The world it is going to.
		// @param parent   What to parent it to there, or null for a root.
		// @return `false` when it could not be written, rebuilt, or either
		//         world is remote. The source is left untouched on failure.
		// @param rebuilt  Optional output pairing each moved source instance with
		//                 its rebuilt instance in `target`.
		// @param announce Whether to select the result and report the move.
		// @param moving   Other roots moving in the same gesture. A Material under
		//                 one of them arrives with it and is not copied here.
		//
		// A Material the subtree wears but does not hold stays behind, and the
		// rebuilt instances bind to an equal one in `target` (`AdmitMaterial`).
		bool MoveInstanceToWorld(
			WorldId source,
			Entity instance,
			WorldId target,
			Entity parent,
			std::vector<std::pair<Entity, Entity>> *rebuilt = nullptr,
			bool announce = true,
			std::span<const Entity> moving = {}
		);

		// Moves several roots of one world into another as one gesture.
		//
		// Each root goes through `MoveInstanceToWorld`, so a root nested under
		// another selected root moves with it rather than on its own. References
		// from one moved subtree to another are captured first and restored on
		// the rebuilt instances afterwards; a reference a removal listener changed
		// during the move is left as the listener wrote it.
		//
		// @param source    The world they are in.
		// @param instances The roots, in selection order.
		// @param target    The world they are going to.
		// @param parent    What to parent them to there, or null for roots.
		// @return `false` when no root moved. A failure part way leaves the roots
		//         already moved in `target` and says how many moved.
		bool MoveInstancesToWorld(
			WorldId source, std::span<const Entity> instances, WorldId target, Entity parent
		);

		// Opens and closes worlds as a player moves between them.
		//
		// **Roblox's place lifecycle, in one process.** A universe of a hundred
		// subareas cannot tick all hundred: the ones nobody is in should cost
		// their storage and nothing else, and the one somebody teleports into
		// has to be running by the time they arrive. `world::WorldState` already
		// has the vocabulary - Active, Idle, Suspended - and this is the policy
		// that drives it.
		//
		// **Only while running.** In Edit nothing ticks anyway, so suspending a
		// world there would be a state change with no effect that an author
		// would then have to undo by hand.
		//
		// **Public for `DrivePlayer`'s reason**, and it is the same reason: the
		// interesting behaviour is a decision about worlds the editor is not
		// running, and there is no way to observe it from outside except by
		// driving a frame of the real editor. A client walking onto a teleport
		// pad used to end that client, and the case that proves it does not is
		// three lines long only because it can call this.
	  public:
		void UpdateWorldLifecycle();

	  private:
		// Records that a world had a reason to be running, now.
		//
		// @param world The world to keep open.
		void Touch(WorldId world);

		// Moves the studio's player into a world, waking it if it is closed.
		//
		// **Wakes before it sends, not after.** A teleport routed to a
		// suspended world is delivered - the directory still knows it - and
		// then sits in an inbox nothing is draining, because a suspended world
		// does not tick. Waking first is what makes arrival mean arrival.
		//
		// @param target The world to move to.
		// @return `false` when the world is unknown or remote.
		bool TeleportPlayer(WorldId target);

		// How many instances a scene holds, recounted on a clock.
		//
		// @param world The scene.
		// @return The count, at most half a second old.
		size_t InstanceCountOf(WorldId world);

		// Copies a scene, under a free name derived from the original.
		//
		// @param source The scene to copy.
		// @return `false` when it could not be written or read back.
		bool DuplicateWorld(WorldId source);

		// Renames a scene by writing it out and reading it back.
		//
		// **`world::Universe` has no rename and should not grow one**: a world's
		// name is what a bus envelope, a subscription and a teleport carry, so
		// renaming a live world strands its pending traffic. In Edit mode there
		// is none, which is why this is refused while a game is running.
		//
		// @param world  The scene to rename.
		// @param wanted The new name.
		// @return `false` when the name is taken or the round trip failed.
		bool RenameWorld(WorldId world, engine::core::Name wanted);

		// Applies everything the tree queued, from outside `Universe::Enter`.
		//
		// **The explorer draws a world's tree from inside `Enter` and every
		// action it offers enters a world itself.** `Universe::Enter` aborts on
		// re-entry rather than allowing it - that is the affinity check doing
		// its job, and it is the only thing standing between a scoped store
		// reference and a data race. So a panel records what was asked for and
		// this applies it once, outside.
		void ApplyPendingActions();

		// --- selection -------------------------------------------------------

		// Makes one viewport the source of truth for Explorer and Properties.
		//
		// @param index 0 is the main viewport, later indices are extra panels.
		void EditThroughViewport(size_t index);

		// Points the editing viewport at a world and moves panel selection with it.
		//
		// @param index The viewport being edited through.
		// @param world The authoritative or client-replica world to show.
		void RetargetEditingViewport(size_t index, WorldId world);

		void Select(WorldId world, Entity instance, bool add);
		// Replaces the instance selection without recording no-op changes.
		// @param world The world containing the selected instances.
		// @param instances The new ordered selection.
		void ReplaceSelection(WorldId world, std::vector<Entity> instances);
		// Replaces an instance selection without allocating for an unchanged list.
		// @param world The world containing the selected instances.
		// @param instances The new ordered selection.
		void ReplaceSelection(WorldId world, std::initializer_list<Entity> instances);
		void ClearSelection();

		// Draws the grid, the axes and the selection outline into every panel
		// that drew this frame.
		//
		// **Called from `DrawInterface` immediately after `DriveCamera`**, for
		// the reason `OverlaySlot` gives at length. Moving this call earlier
		// reintroduces the one-frame swim silently - it still draws, and it
		// still looks right whenever the camera is still.
		void DrawViewportOverlays();
		void CancelGizmoDrag();
		bool GizmoDragStoreMatches();
		bool PrepareGizmoCandidate(engine::world::Universe &candidate, std::string &detail);
		void CancelSurfaceDrag();
		bool SurfaceDragStoreMatches();
		bool PrepareSurfaceCandidate(engine::world::Universe &candidate, std::string &detail);
		bool PrepareGuiCandidate(engine::world::Universe &candidate, std::string &detail);
		void CancelGuiDrag();

		// Compiles and paints the world's own `ScreenGui` tree over one panel.
		//
		// **Over the world image and under the editor's chrome**, which is
		// where a player would see it: it is the game's interface, so it
		// belongs on top of the game and beneath the tools looking at the game.
		//
		// Draws inside the viewport window; keyboard routing happens separately
		// after every panel has had a chance to take focus.
		//
		// @param index Which viewport panel.
		// @param panel The projection already resolved for this panel.
		void DrawViewportGui(size_t index, const PanelProjection &panel);

		// The panel that draws `world`'s plugin overlays and whose view its
		// plugins read through `workspace.CurrentCamera`.
		//
		// The last open panel showing the world that the pointer was over, as
		// of the previous frame, so every panel in one frame agrees. While the
		// pointer is over no such panel the overlay stays in that one, which
		// is Roblox Studio's active view; before the pointer has visited any,
		// it is the first open panel showing the world. One panel showing the
		// world is always the answer.
		//
		// @param world The world whose overlays are being placed.
		// @return The panel index, or `NO_VIEWPORT` when no open panel shows it.
		size_t PluginOverlayViewport(WorldId world);

		// Writes each edit world's pointer and presented view for its plugins
		// from what `DrawViewportGui` recorded, after every panel has drawn.
		// The panel the pointer is over writes them and takes the world's
		// plugin overlays from the next frame; with the pointer over none, the
		// world hears once that it is elsewhere.
		void FeedPluginPointers();

		// Routes keyboard input after all panels have had a chance to take focus.
		void RouteViewportGuiKeyboard();
		// Cancels and forgets the router of one viewport, every viewport showing
		// `world`, or all of them, delivering the cancellation to scripts.
		//@{
		void RetireViewportGuiInput(size_t index);
		void RetireWorldGuiInput(WorldId world);
		void RetireAllGuiInput();
		//@}
		uint64_t ViewportGuiRuntimeIdentity(WorldId world) const;
		void DeliverViewportGuiEvents(WorldId world, std::span<const engine::gui::GuiEvent> events);

		// UI > Preview: the focused viewport's interface scale, text scale,
		// locale and interaction state.
		void DrawGuiPreviewItems();

		// Draws the emulated device's safe-area guide, cutouts, home indicator
		// and title-safe frame over a panel's picture. Nothing for the panel
		// preset or with guides off.
		//
		// @param index    Which viewport panel.
		// @param imageMin The picture's top-left in display pixels.
		// @param imageSize The picture's size in display pixels.
		void DrawDeviceGuides(size_t index, glm::vec2 imageMin, glm::vec2 imageSize);

		// The Emulation dropdown: the focused viewport's device picker and its
		// options.
		void DrawEmulationMenu();

		// Sends this frame's emulated fingers for one panel into the played
		// translator: the left button on a touch device without a mouse. Lifts
		// any held finger when the panel stops owning the pointer or the
		// device stops being one.
		//
		// @param index Which viewport panel.
		// @param owns  Whether this panel owns the pointer this frame.
		void EmulateTouch(size_t index, bool owns);

		// Feeds the fingers `emulate_touch` queued to the played panel's device, and
		// keeps every finger's samples for that panel's interface.
		void PlayQueuedTouches(size_t index);

		// The logical size of the display a panel's device has.
		engine::core::Vector2 DeviceCanvas(size_t index);

		// Says over a panel that a script controls its input, and how to stop it.
		void DrawScriptInputNotice(size_t index);

		// Whether a panel emulates a device that has a touch screen, and one that
		// has no mouse beside it.
		//@{
		bool EmulatesTouch(size_t index);
		bool EmulatesTouchOnly(size_t index);
		//@}

		// How one panel maps between the world and itself, this frame.
		//
		// Built from the camera `PresentWorld` is about to use, so the two
		// agree. See `studio::PanelProjection`.
		//
		// **Call it once per panel per frame.** It resolves a camera - a matrix
		// inverse, a projection and a product, plus a `Universe::Enter` when the
		// panel follows a camera instance - so it is not the sort of thing to
		// ask twice for the same answer. `DrawViewportOverlays` resolves every
		// panel up front and hands the result to the passes that need it, which
		// is also what makes the gizmo and the pick adjudicate one click against
		// one matrix.
		//
		// @param viewport 0 is the main panel, 1..`Extras.size()` the others.
		// @return The mapping, invalid when that panel did not draw.
		PanelProjection ProjectionFor(size_t viewport);

		// Fills a view's ground grid from this editor's own settings.
		//
		// **Here rather than at the call site, because the numbers live in
		// `Overlay.cpp`** - the spacing, the heavy interval, the reach and the
		// idle strength are all constants beside the overlay that used to draw
		// the grid, and a second copy in `Editor.cpp` is two places to change a
		// grid's look.
		//
		// Off for a replica world, for the reason the overlay gives at length: a
		// replica panel is the one picture in this editor that is exactly what a
		// player sees, so editor furniture on it makes "does this look right"
		// impossible to answer.
		//
		// @param view  The request being built.
		// @param shown Which world the panel is showing.
		// @since v0.19
		void ConfigureGroundGrid(engine::render::View &view, WorldId shown) const;

		// Selects whatever is under a panel point.
		//
		// **Builds a `spatial::HashGrid` per click rather than reading the
		// physics broadphase.** A part with no collider is not in the physics
		// index and is still something an author can click on; and in Edit mode
		// the physics world is not stepping, so its index is whatever the last
		// run left. A grid built from the drawables at the moment of the click
		// is correct for both, and a click is not a per-frame cost.
		//
		// **Takes the projection rather than resolving its own.** The click has
		// already been adjudicated against one - the gizmo pass decided it was
		// not a handle grab - and a second `ProjectionFor` would judge the two
		// halves of one click by two matrices that are only equal by argument.
		//
		// @param viewport Which panel.
		// @param point    Where, in screen coordinates.
		// @param add      Whether to add to the selection rather than replace.
		// @param panel    That panel's mapping for this frame.
		void PickInViewport(size_t viewport, float x, float y, bool add, const PanelProjection &panel);

		// Tracks the pointer over a viewport for the active plugin's
		// `PluginMouse`, queuing its events. Takes an exclusive mouse's click
		// away from selection.
		// @since v0.26
		void UpdatePluginMouse(std::span<const PanelProjection> projections);

		// Starts, draws, and commits a rectangle selection begun on empty space.
		// Returns true while the rectangle owns the left mouse gesture.
		bool DragSelectionBox(size_t viewport, const PanelProjection &panel);

		// Fills `Operators` in. Called once, from `Start`, after the universe
		// exists - several polls read it.
		//
		// **One place that knows what the editor can do.** See `Operators.hpp`
		// for why the menus ask this table rather than writing their enable
		// conditions out again.
		void RegisterOperators();

		// The command palette, over `Operators`.
		//
		// **A modal over the whole window rather than a panel**, because it is
		// reached, used and dismissed within one gesture - a dockable palette
		// would be a panel somebody has to find a home for and then look at
		// forever.
		void DrawPalette();

		// The undo stack, as a list somebody can read and click.
		//
		// **Undo is only trustworthy if you can see what it will do.** The Edit
		// menu names the next one; this names all of them, and clicking an entry
		// walks to that point rather than making somebody press Ctrl+Z and count.
		void DrawHistory();

		// What is in the local content store, and how to put things in it.
		//
		// **A view over `cdn::LocalStore` and nothing of its own.** The folder is
		// the index, so this reads the log and calls `ImportFile` - it keeps no
		// list and caches nothing it cannot rebuild. `Assets.cpp` says why the
		// upload is a typed path rather than a file dialog.
		void DrawAssets();

		// Per-content-item pull, decode, residency, and GPU delta facts.
		void DrawAssetProfiler();
		// What processing each asset cost over time, here or at an origin.
		void DrawContentProcessing();

		// Last-tick solver topology, scheduling route, and continuous-collision work.
		void DrawPhysicsSolver();
		void RecordContentAssetPull(
			const engine::core::Name &name, engine::assets::AssetKind kind, uint64_t bytes
		);
		void RecordContentAssetFootprint(
			const engine::core::Name &name,
			uint64_t decodedBytes,
			uint64_t cpuResidentBytes,
			uint64_t gpuResidentBytes
		);
		void RecordContentAssetFailure(const engine::core::Name &name);
		// Starts the counts of a new content client. What is loaded stays loaded and
		// is not decoded a second time, so its footprint stays as well.
		void ForgetContentPulls();

		// The Render Pipeline and Assets Pipeline node editors.
		//
		// **Drawn with an ImGui draw list rather than as a `gui` tree**, which is
		// `DEFERRED.md` D00041's decision: the canvas machinery - layout, edges,
		// hit-testing, selection - is `graph::PipelineView` and
		// `nodeview::CanvasState` and is shared either way, but a `gui` subtree
		// cannot live inside an `ImGui::Begin` block. The engine's own tree would
		// need a render target per open editor; boxes and lines on a draw list need
		// none, and this panel is the editor's chrome rather than a game's UI.
		//@{
		void DrawRenderPipeline();
		void PrepareRenderPipelineCanvas();
		// Shows what other writers of the profile set did, and lays the canvas out
		// again when it shows another document.
		void FollowRenderPipeline();
		// Applies an inspector or library edit to the canvas graph as an undo
		// step; `amend` folds it into the newest step instead.
		bool ApplyRenderPipelineEdit(const engine::ang::Edit &edit, bool amend = false);
		void UndoRenderPipeline();
		void RedoRenderPipeline();
		void DrawRenderPipelineMenus();
		// Asks for the name of a new profile, copy or subsystem.
		void DrawRenderPipelineNaming();
		// Refreshes the pictures, times and statuses of the canvas nodes.
		void DrawRenderPipelinePreviews();
		void DrawRenderPipelineLibrary();
		void DrawRenderPipelineInspector();
		// The ports of the subgraph on the canvas.
		void DrawRenderPipelineBoundary();
		// One node's outputs, each with its format and what it may be stored as.
		void DrawRenderPipelineOutputs(const std::string &id);
		// How deep a pass looks into the world again, and what each level cost.
		void DrawRenderPipelineRecursion(const std::string &id);
		void DrawRenderPipelineSchedule();
		// The frame's layers in the order they draw, and the effects put into them.
		void DrawRenderPipelineLayers();
		void DrawRenderPipelineLighting();
		void DrawPipelineProfile();
		// Points the panel at the viewport on screen. False when there is none.
		bool AimPipelineProfile();
		void DrawRojoSync();
		void DrawProfileWatch();
		void
		DrawProfileImage(engine::core::Name resource, uint32_t width, uint32_t height, float maximumWidth);
		void LoadRenderPipeline(WorldId world, engine::core::Name pipeline);
		// Puts the canvas into the profile set when the renderer accepts it.
		bool SaveRenderPipeline();
		// Removes the set's copy of a built-in subgraph, as one undoable step.
		bool RevertRenderPipeline(engine::core::Name graph);
		// Adds a copy of a subgraph that never changes, as one undoable step.
		bool
		PublishRenderPipeline(engine::core::Name graph, engine::core::Name &published, std::string &error);

		// Replaces one rendering profile with `after`, or removes it for null, as one
		// undoable step in `Commands`, which is how plugin edits through
		// `RenderPipelineService` land. A profile that cannot run yet is taken: a
		// plugin adds a node before it wires it. Refuses, filling `error`, when
		// there is no history to record into.
		bool EditRenderingProfile(
			engine::core::Name profile,
			const engine::graph::PipelineDocument *after,
			std::string description,
			std::string &error
		);

		// Sets one profile from its text, or removes it for empty text. What undo
		// and redo of a `RenderingProfile` command call.
		bool ApplyRenderingProfileText(engine::core::Name profile, const std::string &text);

		// The pipeline as a grid: passes across, resources down, what each does
		// to each where they meet.
		//
		// **A second view of the same graph, not a second graph.** The canvas
		// shows what somebody wired; this shows what will run, in what order,
		// touching what, and how much memory is live while it does - which is a
		// different question and wants a different shape.
		// `graph::PipelineProfile` is the arithmetic and this is only the
		// drawing.
		// The picture and histogram under the access grid use the renderer's
		// nonblocking resource readback. See `ProfileWatched`.

		// Node parameters, including authored shader source, live in the graph
		// canvas widgets. Resource images and channel histograms live under the
		// profile access grid so both views read the same graph document.

		// The asset processing graphs are a separate editor: `DrawAssetPipeline`
		// edits the world's `bake::PipelineSet` on the same canvas library.

		//@}

		// Brings one file, or every file under one folder, into the store.
		//
		// @param given What the person chose or dropped.
		void ImportAssetPath(const std::string &given);

		// What a dropped path does.
		//
		// **Opens the panel as well as importing.** A drop onto a closed one
		// would otherwise be silent: the file lands, the status line updates,
		// and nothing the person can see says so.
		//
		// @param path One dropped file or folder. SDL delivers one event per
		//        path, so a multi-file drop is several calls.
		void DropAssetPath(const std::string &path);

		// One place's contents, as a table somebody can filter and copy from.
		//
		// @param tab Which place, and what it holds - see `AssetCatalogue.hpp`.
		void DrawCatalogueList(const CatalogueTab &tab);

		// How long this editor has been drawing, in seconds.
		//
		// **What animation is played against**, accumulated from the frame delta
		// rather than read from a wall clock - see `Renderer::SetAnimationTime`.
		// A world paused in the editor still animates its interface, which is
		// why this advances with the *frame* and not with a world's tick.
		double AnimationSeconds = 0.0;

		// What is sitting in `raw/`, waiting to be published.
		void DrawRawList();

		// One asset's picture, or a box of the same size when there is none.
		//
		// **The same size either way**, so a row does not change height when its
		// picture arrives - a list that reflows while it loads is one nobody can
		// click in.
		//
		// @param name The asset's name, which is its path under `raw/`.
		// @param side How wide to draw it.
		// @param kind What it is, so an empty box can say something useful.
		void DrawPreview(const std::string &name, float side, engine::assets::AssetKind kind);

		// The same picture, painted at a screen position and reserving nothing.
		//
		// **For a caller that has already reserved the space**, which a content
		// list's row has: the row is one `Selectable` and everything over it is
		// painted, so a preview submitted as an item there would be a second hit
		// target and a second copy of the row's geometry.
		// `studio/AssetRow.hpp` carries the whole rule.
		//
		// **Two floats rather than an `ImVec2`**, for the reason this header
		// forward-declares `ImGuiTableSortSpecs` instead of including imgui: it
		// is included by every panel and by the tests, and dragging a UI library
		// in to name one parameter type is a cost every one of them pays. A
		// forward declaration will not do here - the type is passed by value.
		//
		// @param cornerX Left edge, in screen space.
		// @param cornerY Top edge, in screen space.
		// @param side    How wide and tall to paint it.
		// @param name    The asset's name, which is its path under `raw/`.
		// @param kind    What it is, for the glyph when there is no picture.
		void PaintPreview(
			float cornerX, float cornerY, float side, const std::string &name, engine::assets::AssetKind kind
		);

		// Orders a catalogue view by whatever headers were clicked.
		//
		// **The view and never `AssetTabs`.** That is what each place said it
		// holds, in name order, and the merged tab is built from it - a header
		// click must not reorder what another tab is looking at.
		//
		// @param rows The view to order, in place.
		// @param specs Which headers were clicked, most significant first.
		// @param showSource Whether the table has the merged tab's extra
		//        column - which is what decides whether column three is the
		//        source or the address.
		void SortCatalogue(
			std::vector<const CatalogueEntry *> &rows, const ImGuiTableSortSpecs *specs, bool showSource
		);

		// The same for the raw view.
		void SortRaw(std::vector<const engine::assets::RawEntry *> &rows, const ImGuiTableSortSpecs *specs);

		// Re-reads both halves of the store.
		//
		// **Called when the panel opens and after anything changes it**, never
		// per frame: listing `raw/` stats every file and reading the manifest
		// parses one.
		void RefreshStoreContents();

		// A small picture of an asset, for a row in a list.
		//
		// **Asked for while drawing and built between frames.** Returning null
		// is the ordinary answer the first time a row appears - the caller draws
		// its placeholder and the picture arrives a frame or two later. See
		// `Thumbnails.cpp` for why it is not built here.
		//
		// **Three outcomes rather than two**, which is the correction
		// `Preview.hpp` opens with: a file refused for its size and a file that
		// would not decode are different situations and a person can act on
		// only one of them.
		//
		// @param name  The asset's name, which is also its path under `raw/`.
		// @param state Filled in with what happened.
		// @return The backend handle to draw, or nullptr when there is none.
		void *ThumbnailFor(const std::string &name, PreviewState &state);

		// Uploads the thumbnails that were read, has more of the queue read, and evicts old ones.
		void PumpThumbnails();

		// Drives the preview slot for a rendered row nobody is pointing at.
		//
		// **The fix for a material that only appeared when hovered.** A mesh and
		// a material have no bitmap - their picture is a render - and nothing
		// asked for one until the cursor arrived, so a store full of materials
		// drew a grid of dashes until somebody swept the mouse over it.
		//
		// One at a time, because there is one slot and the round robin gives it
		// one turn in N. `RenderPreviewSlot` caches what it drew, so a row that
		// has had its turn keeps its picture and the queue moves on - a list
		// fills in over the next few frames and then costs nothing.
		//
		// **Hover still wins.** This runs before `DrawHoverPreview`, which
		// overwrites the request with whatever is under the cursor: the row
		// somebody is looking at is worth more than the one that happened to be
		// next.
		void PumpRenderedPreviews();

		// Rows drawn this frame whose picture is a render and is not cached yet.
		//
		// Recorded by `PaintPreview` while the list is drawn, so it is exactly
		// what was on screen - a queue built from the whole store would spend
		// the editor's frames on rows nobody had scrolled to.
		std::vector<std::string> PreviewQueue;

		// What one asset's preview is registered under in the texture table.
		//
		// **Prefixed, so a preview can never be sampled as content**: the
		// renderer resolves a part's texture out of the same table by name, and
		// a 64-pixel thumbnail under the real name would replace the real one.
		static std::string ThumbnailTextureName(const std::string &name);

	  private:
		// Uploads what the background tasks have read.
		void LandThumbnails();

		// One asset's preview, and when its row was last drawn.
		struct Entry {
			// Null for an asset with no preview - a mesh, an archive, a file
			// from another machine. **Cached as null rather than retried**, or
			// its row would queue a decode on every frame it is visible.
			void *Handle = nullptr;

			// Why, when there is no handle.
			PreviewState State = PreviewState::Pending;

			uint64_t LastSeen = 0;
		};

		std::unordered_map<std::string, Entry> Thumbnails;

		// Asked for while drawing, read for `PumpThumbnails`.
		std::vector<std::string> ThumbnailQueue;

		// Frames, for the eviction order. Not a clock - nothing here needs one.
		uint64_t ThumbnailClock = 0;

		// Keeps what the preview slot just drew, so a row can show it later.
		//
		// **This is what makes a rendered preview outlive the cursor.** Without
		// it a mesh or a material has a picture only while it is hovered, which
		// is `DEFERRED.md` D00033. Cheap and idempotent: an asset already
		// holding a handle is left alone, so the turntable does not recreate a
		// texture every frame.
		//
		// @param name The asset whose preview is in the slot.
		void CachePreviewThumbnail(const std::string &name);

		// Decodes, uploads and measures one mesh.
		PreviewState BuildPreviewMesh(const std::string &name);

		// Reads a material and uploads its maps for the preview sphere.
		//
		// **Ready with no valid map is a real outcome, not a failure**: a
		// material that names no maps previews as a bare sphere, which is
		// what that material actually puts on a part. A material that names one
		// this machine does not have is `Unavailable` instead, because a grey
		// ball would be a picture of something the material is not.
		//
		// @param name       The `.amat`'s published name.
		// @param appearance Filled with the names the sheets were registered under.
		// @return Whether a preview can be drawn.
		PreviewState
		BuildPreviewMaterial(const std::string &name, engine::scene::SurfaceAppearance &appearance);

		// What a preview mesh is registered under, prefixed so it can never be
		// drawn as content.
		static std::string PreviewMeshName(const std::string &name);

		// A mesh's true extent, for framing the camera on it.
		// Defined in `src/EditorState.hpp`.
		struct PreviewBounds;

		// Which meshes have been tried, and how each went.
		std::unordered_map<std::string, PreviewState> PreviewMeshes;

		// The bounds of the ones that loaded.
		// The members whose types would pull heavy headers into this one,
		// owned here and defined in `src/EditorState.hpp`. Each is reachable by
		// its own name through a reference, so callers write `Renderer.X` as
		// before. Declared ahead of every one of those references, which bind to
		// it as they are built. `Shutdown` tears the renderer down explicitly,
		// so it outliving the members declared between here and its old place
		// changes nothing.
		std::unique_ptr<EditorState> State;

		// Turns plugin script writes into commands. See `src/ScriptEdits.hpp`;
		// `ScriptEditWindow` marks where plugin code runs.
		ScriptEditCapture &ScriptEdits;
		friend class ScriptEditWindow;

		std::unordered_map<std::string, PreviewBounds> &PreviewMeshBounds;

		// What the preview slot should draw on its next turn, or empty.
		std::string PreviewWanted;

		// Whose picture is in the preview slot right now.
		//
		// **One slot, so one row.** `PaintPreview` draws this texture in place of
		// the kind glyph for the row it belongs to, which is what makes a hovered
		// mesh turn in its own 48-pixel square instead of staying an `M`. A row
		// that drew the slot without comparing names would show the hovered
		// mesh's picture in every mesh row on screen.
		std::string PreviewShowing;

		// The row the cursor is over this frame, before the delay.
		std::string HoverCandidate;

		// What kind that row's asset is.
		engine::assets::AssetKind HoverKind = engine::assets::AssetKind::Unknown;

		// Whether any row claimed the cursor this frame.
		bool HoverSeen = false;

		// The row the delay is counting for. **The token from the reference, as
		// state rather than a deferred callback** - a different row resets it,
		// so a superseded hover cannot land a quarter second after the cursor
		// left.
		std::string HoverPending;

		// How long it has been counted for.
		double HoverElapsed = 0.0;

		// What is actually on screen, or empty.
		std::string HoverShowing;

		// How wide that target should be.
		uint32_t PreviewSide = 132;

	  public:
		// Publishes `raw/` into `processed/`.
		//
		// @param hexSeed 64 hex characters of Ed25519 seed. Not stored.
		bool PublishAssets(const std::string &hexSeed);

		// A modal listing the store's published assets of one kind.
		//
		// **What replaces typing a mesh name and finding out later.** An unknown
		// name is a part drawn with the missing-mesh marker, which is also what
		// a mesh that has not streamed in yet looks like - so the old text field
		// had no failure a person could see. See `AssetPicker.cpp`.
		//
		// @param title  The popup id, which `OpenPopup` was given.
		// @param kind   Which assets to list.
		// @param chosen The selection, in and out. Emptied by Clear.
		// @return `true` on the frame it is confirmed.
		bool DrawAssetPicker(const char *title, engine::assets::AssetKind kind, std::string &chosen);

		// Loads a mesh into the renderer so a preview can draw it.
		//
		// **Read from `raw/<name>` and decoded as `assets::Mesh`**, the same
		// path a thumbnail takes and for the same reason - no delivery client,
		// no chunk reassembly. A source format that has not been baked is
		// `Unavailable`, and the caption says to run `assetc`.
		//
		// @param name The asset's name.
		// @return Whether it can be previewed, and why not when it cannot.
		PreviewState LoadPreviewMesh(const std::string &name);

		// Asks the render rotation to draw this mesh into the preview slot.
		//
		// @param name The mesh, already through `LoadPreviewMesh`.
		// @param side How wide the target should be.
		// @return Whether the mesh is known well enough to draw.
		bool DrawPreviewViewport(const std::string &name, float side);

		// Draws whatever `DrawPreviewViewport` last asked for.
		//
		// **Called from `PresentWorld`'s rotation and never twice a frame**:
		// `Renderer::Render` owns the swapchain and the present, so a second
		// call a frame would be a second present. See `MeshPreview.cpp`.
		//
		// @return Whether it drew, so the rotation knows it spent its turn.
		bool RenderPreviewSlot();

		// Offers the item just drawn as the hover preview's subject.
		//
		// **Called right after the row's widget**, because it reads
		// `IsItemHovered`. A quarter-second delay and a token keep dragging the
		// cursor down a list from opening three hundred previews - see
		// `HoverPreview.cpp`, which takes both from `explorer-plus`.
		//
		// @param name The asset the row is about.
		// @param kind What it is, which decides whether the preview is a picture
		//        or a render.
		void HoverPreview(const std::string &name, engine::assets::AssetKind kind);

		// Settles the hover state once a list has finished drawing.
		//
		// **After the loop and never inside it**: every row calling this would
		// have each one cancelling the next.
		//
		// @param frameSeconds How long the last frame took, for the delay.
		void EndHoverPreview(double frameSeconds);

		// Draws the preview panel, if the delay has elapsed.
		void DrawHoverPreview();

		// Every asset the worlds name, one tile each. See `Gallery.cpp`.
		void DrawGallery();

		// Walks every world for every content-naming property.
		//
		// **Rebuilt on demand and never per frame**: this is the one thing in
		// the assets panel that scales with the scene rather than with the
		// store.
		void RebuildGallery();

		// Whether the gallery has been walked since it was last invalidated.
		//
		// **Separate from `Gallery.empty()`, which is what it used to be gated
		// on.** A world that names no assets produces an empty gallery, and
		// reading that as "not scanned yet" walked every entity of every world
		// on every frame the panel was open.
		bool GalleryScanned = false;

		// Selects every instance using one asset.
		//
		// The gesture the gallery exists for - "where is this texture actually
		// used" is the question somebody has before they change one.
		void SelectGalleryUsers(const GalleryEntry &entry);

		// Re-reads the store's manifest into `PickerContents`.
		//
		// **Called when a picker opens and by its Refresh button, never per
		// frame.** Reading a manifest is opening and parsing a file.
		void RefreshPickerContents();

		// Whether the picker is showing `raw/` rather than the manifest.
		bool PickerShowRaw = false;

		// The raw source somebody picked, while it cooks. Its asset name exists
		// only once the cook ends well.
		uint64_t PickerImport = 0;
		bool PickerImportConfirms = false;

		// Draws the raw half of the picker: unbaked sources, cooked when picked.
		void DrawRawPickerRows(engine::assets::AssetKind kind, std::string &chosen, bool &confirmed);

		// The Use/Cancel/Clear row and the popup's close. Shared by both tabs.
		bool FinishAssetPicker(std::string &chosen, bool confirmed);

		// A raw entry's path relative to `raw/`, which is what a baker takes.
		static std::string RawRelativePath(const engine::assets::RawEntry &entry);

		// Cooks sources out of the store's `raw/`, in the background.
		//
		// @return The import's ticket, for `AssetImports::Find`.
		uint64_t CookRawAssets(std::vector<std::string> sources);

		// Cooks files of a raw folder where they are, in the background.
		//
		// **For a folder this editor does not own.** `ContentSources::MemoryOnly`
		// decides whether the results also land in the store's `baked/`. On,
		// which is the default, nothing is written anywhere.
		//
		// **A model's textures are separate files and are not dragged in with
		// it.** The cook rewrites its references to the names those files would
		// have, so loading them too is what makes the model textured.
		//
		// @param folder  The raw folder, as configured.
		// @param sources The files inside it, as `RawFolderAssets` reported them.
		void LoadRawAssets(const std::filesystem::path &folder, std::vector<std::string> sources);

		// Registers what the import job has ready, a bounded amount each frame.
		void PumpAssetImports();

		// The import job's row in the assets panel: options, progress, findings.
		void DrawAssetImport();

		// Hands a freshly baked file to this editor's renderer.
		//
		// **So a picked asset appears in the viewport before any publish**,
		// which is the whole point of baking on demand. Textures and meshes
		// only; everything else reaches a runtime through a publish.
		//@{
		void RegisterBakedAsset(std::span<const std::byte> bytes, const std::string &name);
		void RegisterReadyAsset(ReadyAsset &asset);
		//@}

		// Gives a newly opened authoring or replica world the facts for content
		// this editor already registered with its renderer.
		void ApplyKnownContentFacts(engine::ecs::Store &store) const;

		// Keeps a world's `script::SourceRoot` across Play, Stop and reload:
		// records the one `from` carries and gives it to `to`, which may be the
		// same world restored or a Play client's replica. A client never reads
		// a project's relative paths from Studio's own directory.
		void HandSourceRoot(engine::world::WorldId from, engine::world::WorldId to);

		// What is moving between this editor and its origins.
		//
		// **The panel that makes `ContentSources` observable.** The settings
		// were saved and loaded since v0.9 and nothing ever built a client from
		// them, so a wrong key and a working one looked identical. See
		// `Network.cpp`.
		void DrawNetwork();

		// Who else is editing, and how to invite them. `TeamCreate.cpp`.
		void DrawTeamCreate();

		// The main-menu entry points into the same collaboration state as the
		// panel. Keeping the actions here prevents the menu and panel from growing
		// separate hosting rules.
		//@{
		void DrawTeamCreateMenu();
		void WatchForTeam();
		void HostTeam();
		void JoinTeam(const engine::net::Endpoint &address, bool privateSession);
		void LeaveTeam();
		//@}

		// Team test, from the panel and the menu. The host saves a copy of the
		// place and serves it; anybody in the session joins with a client; a
		// guest asks the host to start one. See `TeamCreate`.
		//@{
		void StartTeamTest();
		void StopTeamTest();
		void JoinTeamTest();
		void RequestTeamTest();
		// The panel's team test rows, shared by host and guest.
		void DrawTeamTest();
		// Tells this editor's person, once, that a test has started or ended.
		void NoticeTeamTest();
		//@}

		// The session's chat. Its own panel so it can sit docked beside the
		// viewport while the rest of Team Create is closed.
		void DrawTeamChat();

		// Gives one world everything this editor expects every world to have.
		//
		// **Five call sites wrote three lines each and one of them wrote two**,
		// which is how a world restored by Stop ended up without services while
		// every other path had them. A new place, an opened file, an imported
		// world, a merged one and a restored one are all the same question -
		// what does a world need before anybody looks at it - and the answer
		// belongs in one place.
		//
		// Every part of it is idempotent, which is what lets it run on a world
		// that already has some of it: a game saved before services existed gets
		// them here and one saved after gets nothing back.
		//
		// @param store   The world.
		// @param systems Its scheduler.
		// @since v0.13
		static void PrepareWorld(engine::ecs::Store &store, engine::ecs::Scheduler &systems);

		// `PrepareWorld` on a world this editor holds, plus the settings that
		// only the world's handle can answer for.
		//
		// **The reason `PrepareWorld` is not simply called with the settings.**
		// It is a function pointer at five call sites and takes what a store
		// needs; the physics rate is a property of the *world*, not of its
		// store, so somebody has to read it from the universe first. This is
		// that somebody, and every one of the five now goes through it.
		//
		// @param id The world to prepare.
		void PrepareWorldIn(engine::world::WorldId id);

		// The colours a panel was given, by the title imgui identifies it with.
		//
		// @param panel The panel's title.
		// @return Its override, or an empty one when it has none. The reference
		//         is valid until `Prefs.PanelColours` is next changed.
		// @since v0.13
		const engine::ui::ThemeColours &PanelColoursFor(const char *panel) const;

		// Draws one panel with whatever colours it was given.
		//
		// **The push has to bracket `Begin` and `End`, not sit inside them** -
		// a window's background is read at `Begin`, so an override pushed within
		// the window colours everything except the window. Which is why this
		// wraps the call rather than living in each panel: one place to get it
		// right, and a panel author cannot get it wrong.
		//
		// @param panel The panel's title, as the settings panel lists it.
		// @param body  The draw call.
		// @since v0.13
		template <typename Body> void Skinned(const char *panel, Body &&body) {
			// **One bar per panel, from the one place every panel goes through.**
			// The sixteen tool panels were a single `tools` span - about half of
			// `build interface` - so "which panel costs that" had no answer
			// short of adding a span and rebuilding. A panel that is closed
			// costs its early return and reads as zero, which is the reading
			// that says the list is not the problem.
			//
			// The title is a literal owned for the life of the process, so the
			// stable form is right and nothing is copied per frame. The span and
			// its heap tag read the shown half of a `label###id` title.
			ENGINE_PROFILE_DYNAMIC_STABLE("panel", ShownLabel(panel), engine::core::ProfileCategory::Render);

			const engine::ui::ScopedColours skin(PanelColoursFor(panel));
			body();
		}

		// A prompt that runs a line of Luau against the scene being edited.
		// `CommandBar.cpp`.
		//
		// @since v0.13
		void DrawCommandBar();

		// Runs one command, bracketed by a history recording.
		//
		// **The whole run is one waypoint**, which is the point: a line that
		// moves forty parts is one press of Ctrl+Z, not forty. A run that
		// changed nothing commits nothing, so an empty step never appears in
		// the Edit menu for somebody who typed a query.
		//
		// @param source The Luau to run.
		// @return Whether it compiled and ran without raising.
		// @since v0.13
		bool RunCommand(const std::string &source);

		// Builds the command VM for one world, or keeps the matching live one.
		//
		// @param store The active world's store.
		// @param world The world that owns the store.
		// @return Whether a runtime is ready.
		// @since v0.22
		bool EnsureCommandRuntime(engine::ecs::Store &store, engine::world::WorldId world);

		// Walks the command history for the input's arrow keys.
		//
		// **Public because imgui's callback is a free function** and the only
		// way it reaches an editor is through the user pointer it carries.
		//
		// @param data The callback's data.
		// @return Zero, which is what imgui expects of a history callback.
		// @since v0.13
		int WalkCommandHistory(ImGuiInputTextCallbackData *data);

		// Receives the command field's caret and applies a completion through
		// imgui's public edit callback, keeping its undo state in step.
		//
		// @param data The callback data for the command field.
		// @return Zero, which is what imgui expects of an input callback.
		// @since v0.22
		int EditCommandField(ImGuiInputTextCallbackData *data);

		// The control surface: whether it is listening, and what it offers.
		//
		// **A panel rather than a log line, because the interesting facts about
		// it change.** Whether a client is attached, how many requests have been
		// answered and which tools this program declares are all things somebody
		// checks while debugging an agent, and the startup line said the first
		// two once and the third never.
		void DrawControl();

		// Starts the control server, or stops it.
		//
		// **One button rather than a setting that needs a restart.** The port is
		// a setting; whether the socket is open is a decision somebody makes
		// while working, and an editor that had to be relaunched to answer an
		// agent is one nobody would use that way.
		void ToggleControl();

		// Discovers, starts and beats the plugins. See `studio/Plugins.hpp`.
		//@{
		void LoadPlugins(bool preservePlaytest = false);
		void LoadPluginsNow(bool preservePlaytest);
		void PumpPlugins(float delta);
		//@}

		// Takes Studio's plugins off a world whose store is about to go. Their
		// VMs borrow the store they were started against, which stays that one
		// when another world becomes active, so this asks the plugins and not
		// `Active`. Plugins of another world are started again on the active one;
		// for the active world itself the caller does that once it is replaced.
		void DetachStudioPlugins(WorldId world);

		// Runs plugin history calls that waited for a safe point.
		//
		// A plugin's `ChangeHistoryService` undo, redo, cancel, reset or
		// enable made from inside an editor callback would replay commands under
		// the frame that is still running the plugin. Such a call suspends the
		// plugin and lands in its `PendingHistory`; this runs each one, oldest
		// first, once nothing is on the stack, and answers the plugin through
		// `Runtime::ResolveHostCall`. The plugin resumes at its next heartbeat.
		//
		// Does nothing while `WorldLifecycleBlocked`.
		void RunPendingPluginHistory();

		// The last token handed to a suspended plugin call: a deferred history
		// call or a `PluginMenu:ShowAsync`.
		uint64_t PluginHistoryTokens = 0;

		// Plugin panel drawing and playtest plugin lifetimes.
		//@{
		void DrawPlugins();
		void DrawRobloxImport();
		// Reads and analyses a Roblox file on a worker. The panel shows how far
		// it is. False when an import is still running.
		bool BeginRobloxAnalysis(const std::filesystem::path &path);
		// Builds the analysed place on a worker, to be added as a new world.
		// False without an analysed place or while an import is running.
		bool BeginRobloxImport();
		// Whether a worker is reading, analysing or building a Roblox place.
		bool RobloxImportInProgress() const;
		// Stops that worker. What it had made is dropped.
		void CancelRobloxImport();
		// Takes what the worker finished. Called once a frame.
		void PumpRobloxImport();
		void InstallRobloxPlace(RobloxBuiltPlace &built);
		// Reads the saved asset and class choices the first time.
		bool LoadRobloxMappings(std::string &error);
		void StartPlaytestPlugins(WorldId world, PluginRunTarget target);
		void StopPlaytestPlugins(WorldId world);
		void StopAllPlaytestPlugins();

		// The ribbon's Plugins row: every running plugin's toolbars.
		//
		// **On the ribbon rather than inside the Plugins panel, since v0.14.**
		// A plugin's toolbar is a tool - it is pressed while working, next to
		// the manipulators and the insert buttons - and it used to be reachable
		// only by opening a panel that is otherwise about *managing* plugins:
		// what is installed, what faulted, why. Those are two different visits,
		// and the frequent one was behind the rare one.
		//
		// The panel keeps the half it was right about: the table, the reload,
		// and the checkboxes that reopen a widget somebody closed.
		void DrawPluginTools();

		// Draws the complete plugin-owned ribbon, including Default Studio.
		void DrawPluginToolbar();

		// Invalidates the cached projection after a plugin or toolbar preference
		// changes its layout declarations.
		void InvalidateToolbarLayout();

		// Editors for toolbar composition and plugin dock-widget defaults.
		//@{
		void DrawToolbarEditor();
		void DrawDockWidgetEditor();
		//@}

		// Draws every open plugin panel, each in its own window.
		void DrawPluginWidgets();
		// Settles a script widget's open state between `PluginWidget::Open`,
		// which menus write, and its `Enabled`, which the script writes.
		void SyncScriptWidgetOpen(PluginPresentation &plugin);

		// The context menu a plugin's `PluginMenu:ShowAsync` opened, if any.
		// The choice is held until `ResolvePluginMenus` answers the caller.
		void DrawPluginMenuPopups();

		// Resumes `ShowAsync` callers whose menu closed, from the plugin beat.
		void ResolvePluginMenus();

		// Answers file calls whose dialog closed, from the plugin beat: writes
		// or reads the chosen path and resumes the caller. An answer whose
		// plugin is gone is dropped.
		//
		// @param plugins The plugins whose `Filing` may be waiting.
		// @since v0.26.1
		void ResolvePluginFiles(std::vector<LoadedPlugin> &plugins);

		// The dialogs and clipboard plugin file calls use. Swapped in tests.
		//
		// @since v0.26.1
		std::unique_ptr<PluginNative> PluginNativeHost = MakeSdlPluginNative(&Window);

		// Where `PluginNativeHost` answers land until `ResolvePluginFiles`.
		std::shared_ptr<PluginDialogAnswers> PluginDialogMailbox = std::make_shared<PluginDialogAnswers>();

		// Draws one native control group contributed by Default Studio.
		void DrawBuiltinStudioTool(BuiltinStudioTool tool);

		// Calls one of a plugin's handlers, counting a raise as a fault.
		//
		// @param plugin    Whose handler.
		// @param callback  What to call.
		// @param drawing   Whether the widget calls are legal inside it.
		// @param arguments What to pass it. Empty for a handler that takes
		//        none - a render callback and a toolbar button both do; the
		//        `ChangeHistoryService` events are what this exists for, and
		//        they carry a waypoint's name and the operation it finished
		//        with.
		void InvokePlugin(
			LoadedPlugin &plugin,
			engine::script::HostCallback callback,
			bool drawing,
			engine::script::HostArguments arguments = {}
		);

		// Fires a host event (`Click`, `Triggered`, `Deactivation`, ...) on one
		// of a plugin's instances, counting a raise as a fault like
		// `InvokePlugin` does.
		//
		// @since v0.26
		void FirePluginEvent(
			LoadedPlugin &plugin,
			Entity subject,
			std::string_view event,
			engine::script::HostArguments arguments = {}
		);

		// Makes `plugin` the one active plugin, firing `Deactivation` on the
		// one it replaces. A null plugin deactivates whichever is active.
		//
		// @since v0.26
		void ActivatePlugin(LoadedPlugin *plugin, bool exclusiveMouse);

		// The plugin menu: a toggle per installed plugin, persisted like the
		// manager's, the manager and reload rows, then every plugin action
		// under a heading named after its plugin. Drawn inside a menu or popup.
		// @since v0.26
		void DrawPluginMenu();

		// Where the pointer is over a viewport, for `PluginMouse`. Updated by
		// the overlay each frame while a plugin is active; its events are
		// queued and fired from `PumpPlugins`, outside any drawing.
		//
		// @since v0.26
		struct PluginMouseState {
			bool Valid = false;
			float X = 0.0f;
			float Y = 0.0f;
			float ViewSizeX = 0.0f;
			float ViewSizeY = 0.0f;
			engine::core::CFrame Hit;
			engine::core::Vector3 Origin;
			Entity Target;
		};
		PluginMouseState PluginMouse;
		std::vector<std::string> PendingPluginMouseEvents;

		// Points the command log at the plugins and, when one is open, at the
		// team-create edit stream.
		//
		// **One watcher, fanned out here.** `CommandLog` has one seam because a
		// log that knew what a plugin was would be a log that knows what an
		// editor is; deciding who hears about a waypoint is this class's job
		// and nobody else's.
		//
		// @since v0.13
		void InstallHistoryWatcher();

		//@}

		// Publishes the selection into the world as `studio.Selected`.
		//
		// **The bridge a plugin reads the selection through**, and the reason
		// there is no selection *API*: a selection is per-entity state about the
		// world, which is what a component is for. Called once a frame from the
		// plugin pump, and only when something changed - a tag written every
		// frame would move `Store::ChangeVersion` every frame and defeat the
		// gate the physics broad phase reads.
		void PublishSelection();

		// **The plugin surface is a friend rather than a widening of this
		// class.** It is the editor's own half of the seam and lives in
		// `PluginSurface.cpp`; making `Select` public so one file could call it
		// would offer it to every other file too, which is the opposite of what
		// a plugin API is for.
		friend class PluginSurface;

		// The active world's name, for a plugin that wants to say which scene it
		// is looking at.
		//
		// @return The name, or empty when there is none.
		std::string ActiveWorldName() const;

		// Whether there is a scene to act on.
		//
		// @return `true` when a world is active.
		bool HasActiveWorld() const;

		// Runs `body` against the world the selection belongs to.
		//
		// **One entry point, because a plugin call is not allowed to guess.**
		// Every host call that touches storage goes through this, so a call made
		// when nothing is open is a no-op rather than a crash - and there is one
		// place that knows which world "the world" means.
		//
		// @param body What to run. Not called when there is no world.
		void WithSelectionWorld(const std::function<void(engine::ecs::Store &)> &body);

		// What was published last, so the frame that changed nothing does
		// nothing. Sorted, because it is compared against a sorted selection.
		std::vector<Entity> PublishedSelection;

		// Set when `PublishSelection` publishes a change, and cleared once
		// plugins have heard `Selection.SelectionChanged` for it.
		bool PluginSelectionChanged = false;

		// Reads the config folder, and moves anything found beside the binary.
		//
		// **The move is one-way and happens once.** `studio-content.ini` and
		// `studio-keybinds.ini` lived in `Paths::Base()`, which is the build
		// directory for anybody working on the engine - so a `just build`
		// against another preset read as a fresh install and deleting the build
		// directory threw somebody's keybinds away. Reading the old location
		// when the new one has nothing is what stops this change from being that
		// same loss one more time.
		void LoadConfiguration();

		// Writes the config folder, on the way out.
		//
		// **Not on every edit**, which is `Keybinds::Save`'s own rule: the
		// preferences page changes a value as somebody drags a slider, and a
		// file rewritten per frame is a file that records a half-finished drag.
		//
		// Does nothing when `LoadConfiguration` never ran. A start that fails
		// before it, such as a renderer with no supported pipeline tier, still
		// shuts down, and saving then would write every default over the files.
		void SaveConfiguration();

		// Set by `LoadConfiguration`; what `SaveConfiguration` checks.
		bool ConfigurationLoaded = false;

		// Builds the delivery client and the uploader from the current sources.
		//
		// Called at start-up and whenever the Content page is edited, because a
		// role or an address changed there decides which of the two a row
		// belongs to.
		void RebuildContentClients();

		// Drives both, and samples what they have moved.
		//
		// @param frameSeconds How long the last frame took.
		void PumpContent(double frameSeconds);

		// Tells Discord what is being edited, and keeps that connection alive.
		//
		// Cheap when nothing is configured: one null check. Safe every frame -
		// `discord::Link` sends only what changed and only as often as the
		// protocol allows.
		//
		// @param nowSeconds The editor's monotonic clock.
		// @since v0.17
		void PumpDiscord(double nowSeconds);

		// What the Discord templates can name, filled from this frame.
		//
		// **Rebuilt every pump rather than cached against a dirty flag.** It is
		// five short strings, and the alternative is a sixth copy of facts the
		// ECS already owns - which is the drift `AGENTS.md` rule 2 is about.
		//
		// @return The tokens and what they resolve to.
		// @since v0.17
		// Not `const`: `InstanceCountOf` recounts on a clock and caches what it
		// found, which is a mutation this has no business hiding.
		discord::Facts DiscordFacts();

		// The activity `PumpDiscord` publishes, from `Prefs.Discord` and
		// `DiscordFacts`.
		//
		// Separate from the pump so the Preferences page can render exactly
		// what would be sent without sending it.
		//
		// @return The card.
		// @since v0.17
		discord::Activity DiscordActivity();

		// Takes what the delivery client has finished and registers it.
		//
		// **The editor fetches content, which it did not before at all.** Its
		// delivery client existed and nothing ever asked it for anything, so a
		// `MeshPart` drew the fallback cube however good its `MeshId` was.
		void DrainContent();

		// Registers one decoded mesh, texture or sound, and tells every open world.
		void RegisterDecoded(client::DecodedContent &asset);

		// Gives every open world, and those to come, the collision shapes that are ready.
		void CollectContentShapes();

		// Rebuilds `PublishedMeshNames` from the signed manifest.
		//
		// **Names, not content.** It is what makes
		// `ContentService:GetPublishedMeshes()` answerable, and naming one of them
		// is still what fetches it - see `scene/PublishedCatalogue.hpp`.
		void PublishManifestNames();

		// Makes sure every open world holds `PublishedMeshNames`.
		//
		// **Every pump, because worlds appear after the catalogue does** - Play
		// mints a server world and a client replica, and both run scripts.
		// Guarded on the count, so the steady case is a comparison.
		void OfferPublishedNames();

		// The mesh names the store published, filtered to what a runtime reads.
		std::vector<engine::core::Name> PublishedMeshNames;

		// Asks for what the open worlds name and has not been asked for, a
		// bounded number of them per pump.
		//
		// **Bounded because the unit that travels is a bundle**, and asking for
		// everything at once resolves, verifies and decompresses all of it on
		// this thread - which is what made the editor freeze for half a minute
		// on start-up before anything was demand-driven.
		void RequestShownContent();

		// Asks for one asset, once.
		//
		// @return Whether this call issued a request, so the caller can bound
		//         how many it starts in one pump.
		bool RequestContentAsset(const engine::core::Name &asset);

		// Runs `body` inside every open world.
		void EachOpenWorld(const std::function<void(engine::ecs::Store &)> &body);

		// Whether the catalogue has been seen to open.
		//
		// **Not "whether the requests have been issued", which is what this used
		// to mean.** Nothing is requested up front any more - a world names an
		// asset or it is not fetched - so this only gates `RequestShownContent`
		// on there being a catalogue to ask.
		bool ContentRequested = false;

		// The total the summary last reported, so the next one is logged only
		// when something has actually arrived since.
		//
		// **A total rather than a flag**, because an editor keeps naming content
		// after start-up - see `DrainContent`, where a once-only report meant
		// every asset chosen from a picker loaded without a word.
		size_t ContentReportedTotal = 0;

		// How much of each kind has been registered into the renderer.
		//
		// Reported together, because "7 meshes, 16 textures" is what says a
		// scene arrived and a bare total is not - a store that delivered every
		// texture and no mesh reads as working until somebody looks at it.
		//@{
		size_t ContentMeshes = 0;

		// What each registered mesh is, so a world can be told after the fact.
		//
		// **Because the catalogue was arrival-driven and a world is not.**
		// `RecordMesh` runs once, into whatever worlds were open when the bytes
		// landed - so a world created afterwards, or opened from a file, never
		// hears about a mesh it is full of parts naming. Its
		// `MeshPart.TrianglesCount` reads zero for ever while the geometry draws
		// perfectly, which is the properties panel appearing not to update.
		//
		// The renderer holds the geometry and answers `MeshExtentOf`, but it
		// keeps neither a triangle count nor the sheets a submesh named - those
		// are world data and this is where the editor learned them. Kept rather
		// than re-derived, because re-deriving means re-decoding an `.amesh`.
		//
		// @since v0.13
		std::unordered_map<uint32_t, engine::script::MeshFacts> ContentMeshFacts;
		// Each world's project folder by world name, so a restored or reloaded
		// world gets back the `SourceRoot` its snapshot does not carry.
		std::unordered_map<std::string, std::string> SourceRoots;
		std::unordered_map<uint32_t, engine::assets::PlayableClip> ContentAnimationFacts;
		std::unordered_map<uint32_t, engine::scene::FlipbookFacts> &ContentTextureFacts;

		// The collision geometry of every mesh this session has taken in.
		//
		// **The same argument as `ContentMeshFacts`, one layer down.** A hull is
		// baked at intake into the worlds that were open then, so a world
		// created or opened afterwards holds parts naming a mesh whose shape it
		// has never heard of - and a collider that cannot resolve its geometry
		// falls back to the part's bound in silence. `PrepareWorld` merges this
		// into every world this program makes.
		//
		// Kept rather than re-derived for the reason above it: re-deriving means
		// decoding an `.amesh` again and running quickhull over it again.
		//
		// @since v0.17
		// arch-waiver ecs-copy: `mono.server`'s `ContentShapes` argument, in the one
		// other program that takes content in. `PrepareWorld` merges this into every
		// world this program makes, including the ones opened after intake.
		engine::scene::CollisionShapes &ContentShapes;
		size_t ContentTextures = 0;

		// How many shader modules the content store delivered.
		//
		// **Counted, because a pipeline naming a shader that never arrived draws
		// nothing and says so once.** A number beside the mesh and texture
		// counts is how somebody tells "the pipeline is wrong" from "the content
		// has not landed".
		//
		// @since v0.11
		size_t ContentShaders = 0;
		size_t ContentMaterials = 0;
		size_t ContentAnimations = 0;
		//@}

		// Fetches still in flight.
		std::vector<engine::delivery::RequestId> ContentPending;

		// How much delivered content this frame takes from the client.
		//
		// Held across frames rather than made in the loop so the allowance is
		// one object with one meaning; `Begin` is what resets it.
		engine::delivery::IntakeBudget ContentBudget;

		// Requests made while `ContentPending` was being walked.
		std::vector<engine::delivery::RequestId> ContentIssued;

		// Which texture names have been asked for, by `core::Name::Id`.
		std::unordered_set<uint32_t> ContentAsked;

		// A retry with an already resident verified root must not decode, upload or
		// invalidate the scene again.
		ContentResidency ContentResident;
		// Signed image graph documents admitted from the current content session.
		engine::imagegraph::Content &ImageGraphContent;
		// Graph references gathered from content-bearing instances by ECS row.
		std::unordered_map<uint32_t, std::vector<engine::core::Name>> ImageGraphReferences;
		// The graphs of every open world, kept installed on the renderer.
		client::LiveImageGraphs &LiveGraphs;
		// Finds the live graph document for a content asset.
		const engine::imagegraph::Document *FindLiveImageGraph(engine::core::Name asset) const;
		// Rebuilds live graph state after content or input revisions change.
		//
		// @param drawn The worlds about to be drawn, whose graphs take their new inputs. Those of
		//              every other world rest. None is the call of every frame, which uploads the
		//              editable images of all worlds and gives each new graph its first picture.
		bool RefreshLiveImageGraphs(std::span<const WorldId> drawn = {});
		// Records image graph references without a content catalogue, for graphs that
		// need no origin, and asks for the packaged assets the worlds name, which need
		// none either. Gated on each world's content revision like the full scan.
		void CollectOriginFreeContent();
		// Content revision each world last had that collected at.
		std::unordered_map<uint32_t, uint64_t> GraphScannedAtRevision;

		// Last content-reference revision scanned per open world. This is a
		// reader watermark, not a second copy of the world's asset references.
		std::unordered_map<uint32_t, uint64_t> ContentScannedAtRevision;

		// Newly changed names carried by the open worlds, refilled on demand.
		//
		// A member rather than a local in `RequestShownContent` so the buffer's
		// capacity survives the frame. Component-specific revisions decide which
		// worlds need a scan, so an unchanged or merely simulating world is O(1)
		// in its entity count here.
		std::vector<engine::core::Name> WantedContent;

		// Queues every file in the local store's `raw/` for every write source.
		void UploadStore();

		// Asks the delivery client for one asset by name.
		//
		// @param name The content name, as the signed manifest spells it.
		void DownloadAsset(const std::string &name);

		// Files what has arrived into the local store.
		void CollectDownloads();

		// What crosses between worlds, which is the one thing they share.
		//
		// **The rule that nothing crossing a world boundary is a pointer is what
		// makes this panel possible at all.** Every crossing is already a copy
		// with a topic and a payload, so this reads what is there rather than
		// instrumenting a path.
		void DrawBus();

		// Instances matching a class and a property predicate.
		//
		// **Generic over properties for the same reason the properties panel
		// is**: `PropertyDescriptor` is data, so this names no property and
		// gains one the day any module declares it.
		// Rebuilds `FindResults` from `Find` across every world.
		void RunFind();

		// Which script is spending the tick.
		//
		// Reads the interrupt counter the step budget already maintains, so the
		// number is one the VM was counting anyway.
		void DrawScriptProfile();
		// Every runtime of the runs, a world's authority before its clients.
		std::vector<ProfiledRuntime> ProfiledRuntimes() const;
		// Switches source sampling for all of them, and for clients that join.
		void SampleScripts(bool wanted);

		// Per-source aggregation of sampled function and line leaves. Opened from
		// the Script Profiler rather than registered as another unrelated tool.
		void DrawScriptFolds();

		// Native calls made by scripts, as a frame-graph flame view.
		//
		// The data is language-neutral: adapters submit the Script category and
		// retain their own prefix, so adding JavaScript or C# does not need a
		// second profiler window.
		void DrawScripting();

		// What has changed since the file on disk was written.
		void DrawDiff();

		// Re-reads the file and re-writes the live game, then compares them.
		void RefreshDiff();

		// Discovers and parses timestamped save records for the current game.
		void RefreshSavedChanges();

		// Writes one timestamped record after a successful overwrite.
		bool RecordSavedChange(
			const std::filesystem::path &game,
			std::string_view before,
			std::string_view after,
			std::string &error
		);

		// Builds a Rojo project's tree into the active world.
		//
		// **Into the active world rather than a new one**, because a project is
		// how somebody lays out a game they are already working on - and a sync
		// that made a world of its own would leave them with the scene in one
		// place and the scripts in another.
		//
		// @param project The path to `default.project.json`.
		void SyncRojo(const std::filesystem::path &project);

		// `SyncRojo` through the Roblox translator: `RojoBasePlace`, when set,
		// is imported first, then the project syncs on top and every script is
		// linted against what this engine provides.
		void SyncRojoThroughRoblox(const std::filesystem::path &project);

		// Builds every world a `main.universe.json` names.
		//
		// **The universe counterpart of `SyncRojo`, and a separate command
		// rather than a mode of it.** One project file is one world, which is
		// what an author editing a scene wants; a universe file is a whole game
		// laid out as a folder of them, which is what an author opening a
		// checkout wants. Folding the two into one path would mean guessing
		// which they meant from the file's contents.
		//
		// Every world syncs on its own, so a project file with a typo costs its
		// own world and nothing else - the report names which.
		//
		// @param universe The path to `main.universe.json`.
		void SyncRojoWorlds(const std::filesystem::path &universe);

		// Breakpoints, the paused stack, and stepping.
		void DrawDebugger();

		// Call stack watch panel - shows the stack for the selected capture.
		void DrawCallStack();

		// Breakpoints panel - the editor's list and nothing else.
		void DrawBreakpointsWatch();

		// The editor's breakpoints, one per row, with their switches.
		void DrawBreakpointList();

		// One capture's stack and values.
		void DrawCapture(const engine::script::DebugHit &hit);

		// Every iteration of a breakpoint: its values over time, what each one
		// cost, and where that cost went. See `BreakpointHistory.cpp`.
		//
		// @since v0.28
		void DrawBreakpointHistory();

		// One frame's locals or upvalues, as a two-column table.
		//
		// @param values What to show, or null when no frame is chosen.
		// @param empty  What to say when there are none, in words that give the
		//               reason rather than only the absence.
		void DrawDebugValues(const std::vector<engine::script::DebugLocal> *values, const char *empty);

		// Runtime and capture identities keep selection stable when the hit log
		// rolls.
		//@{
		uint64_t SelectedRuntime = 0;
		uint64_t SelectedHit = 0;
		size_t SelectedFrame = 0;
		//@}

		// Reverses the last edit, and tells the author what was reversed.
		//
		// **The selection is cleared rather than repointed.** Undoing a delete
		// gives the subtree a new root handle, so whatever the selection held is
		// either dead or about to be misleading - and a selection pointing at a
		// handle that has been recycled is the failure `CommandLog` is written
		// to avoid, reintroduced one layer up. Clearing is honest; guessing is
		// not.
		void UndoEdit();

		// Reapplies the last undone edit. See `UndoEdit` for the selection.
		void RedoEdit();

		// Whether an instance is in the current selection.
		//
		// @param instance The instance to test.
		// @return `true` when it is selected.
		bool IsSelected(Entity instance) const;

		// What a drag that started on `instance` carries: the whole selection
		// when the instance is part of a multi-selection in `world`, else
		// nothing, which means the instance moves alone.
		// @param world    The world the drag started in.
		// @param instance The instance the drag started on.
		// @return The selected instances, or empty.
		std::vector<Entity> DraggedSelection(WorldId world, Entity instance) const;

		// --- actions ----------------------------------------------------------

		// Replaces everything with an empty game.
		//
		// **Refused while anything is running**, for the reason the Worlds panel
		// states: the snapshot Stop restores was taken before the run began.
		void NewGame();
		// Releases references to worlds before replacing the universe contents.
		void ResetWorldReferences();

		// Interactive operations that can discard the current game.
		enum class DestructiveAction { None, NewGame, OpenGame, Exit };
		// Includes unsaved script buffers as well as world edits.
		bool HasUnsavedChanges() const;
		// Queues an operation until unsaved changes are explicitly discarded.
		void RequestDestructiveAction(DestructiveAction action, std::filesystem::path path = {});
		// Runs the queued operation after confirmation, if one is needed.
		void ExecuteDestructiveAction();
		// Saves, then runs the queued operation. A game with no path opens
		// Save As first and the operation waits in `AfterSaveAction`.
		void SaveThenExecuteDestructiveAction();
		// Runs the operation that waited on a Save As, once it has saved.
		void ResumeAfterSave();

		// Loads a game file, adopting its path.
		//
		// @param path   The `.agame` or `.auniverse` to read.
		// @param remote Remote sources approved for this file, which its streamed
		//               cells may have to come from.
		// @return `false` when it could not be read or is not one.
		bool
		OpenGame(const std::filesystem::path &path, std::span<const engine::delivery::Source> remote = {});

		// `OpenGame` for somebody at the window. A game whose cells are in bundles
		// is opened once a worker has them, behind a progress window that can be
		// cancelled; any other is open when this returns.
		//
		// @param opened Runs after it opened.
		void BeginOpenGame(
			const std::filesystem::path &path,
			std::vector<engine::delivery::Source> remote = {},
			std::function<void()> opened = {}
		);

		// Reads a game into a universe of its own and leaves this one as it is.
		// Null, and said in the log, when it could not be read.
		std::unique_ptr<StagedGame>
		StageGame(const std::filesystem::path &path, std::span<const engine::delivery::Source> remote);

		// Puts a staged game's cells back and makes it the open one.
		bool InstallGame(StagedGame &game, FetchedCells *cells = nullptr);

		// Has a worker fetch bundles behind the progress window, then runs `then`
		// on this thread.
		void BeginCellWait(
			const char *title,
			std::vector<std::string> bundles,
			ContentSources content,
			std::function<void(FetchedCells &)> then
		);

		// Ends a finished wait. Nothing may be in a callback of a world then.
		void PumpCellWait();

		// Reads a multi-file universe into staging and opens its permission
		// summary without changing the current document.
		bool PrepareUniverseOpen(const std::filesystem::path &path);

		// Opens the staged path with only the content access explicitly allowed.
		void AcceptUniverseOpen();

		// Writes the whole game, adopting the path.
		//
		// **Adopting is what separates this from an export**: the title
		// changes, the modified marker clears, and Ctrl+S writes here from then
		// on.
		//
		// @param path Where to write.
		// @return `false` when it could not be written.
		bool SaveGame(const std::filesystem::path &path);

		// Writes every world to `path` as they are, and nothing else: no history row, no
		// new game path and no cleared modified marker.
		bool WriteGameFile(const std::filesystem::path &path, std::string &error) const;

		// Stops every run and writes the game beside the configuration, under a name no
		// file has yet.
		// @return The file, or empty with `error` set.
		std::filesystem::path WriteRecoveryCopy(std::string &error);

		// Keeps the unsaved changes, says where, and ends the loop. For a renderer that
		// can never draw again.
		void CloseAfterDeviceLoss();

		// Opens the Save As prompt with the current path, or a name made from
		// the game's name when it has never been saved. What the File menu,
		// the key and the palette all open.
		void BeginSaveAs();

		// Starts one frozen request after its preflight has passed.
		bool BeginExport(const ExportRequest &request);

		// Cancels outstanding delivery and removes private staging.
		void CancelExport();

		// Whether an export owns staging or delivery work.
		bool ExportInProgress() const;

		// Current named progress phase.
		ExportPhase CurrentExportPhase() const;

		// Public universe metadata shared by Save As and export.
		engine::game::UniverseFileOptions UniverseOptions(bool includePublicCdns) const;

		// Flushes every modified Program and ShaderScript editor buffer.
		// @return False if any buffer could not be written.
		bool FlushExportBuffers();

		// Advances the optional asset copy and writes its captured document when
		// the copy completes. The caller pumps `ContentClient` first.
		void PumpAssetExport();

		// Publishes a fully grounded staging tree.
		void FinishAssetExport();
		// Adds one world file to this universe, keeping what is here.
		//
		// A world whose name is taken arrives under a suffixed one rather than
		// being refused - an import should never silently replace a scene.
		//
		// @param path The world file to read.
		// @return `false` when nothing could be imported.
		bool ImportWorldFile(const std::filesystem::path &path);

		// Polls the background preparation and commits completed bytes on the
		// universe's owner thread.
		void PumpWorldImport();

		// True while the asynchronous world-import preparation still owns staged
		// input.
		bool WorldImportInProgress() const;

		// Adds another game's worlds to this universe, keeping what is here.
		//
		// **Not Open.** Open replaces the universe; this merges into it, which
		// is what `ImportWorldFile` does one level down. A world whose name is
		// taken arrives under a suffixed one rather than being refused.
		//
		// @param path    The `.agame` to read.
		// @param fetched Bundles already here for its cells, or null.
		// @return `false` when nothing could be imported.
		bool ImportUniverseFile(const std::filesystem::path &path, FetchedCells *fetched = nullptr);

		// The same, waiting for its cells behind the progress window first.
		void BeginImportUniverse(const std::filesystem::path &path);

		// Puts the mirror example into a new place, as a script.
		//
		// **A `Script` instance rather than a scene run at edit time.** The
		// example builds its world from code, and running it here would leave
		// the result looking like geometry somebody placed - saved into every
		// file made from a new place, with nothing in the tree to say where it
		// came from. As a script it is content: visible, editable, run by Play
		// and undone by Stop.
		//
		// @param store The world to install it into.
		// @param file The staged example's file name, e.g. `SkyGrid.luau`.
		// @param instanceName What the `Script` is called in the tree.
		void
		InstallExampleScript(engine::ecs::Store &store, std::string_view file, std::string_view instanceName);

		// Adds a world holding one of the shipped example scenes.
		//
		// **What makes an example something a person can open rather than
		// something a `--script` flag can.** The template that a new place is
		// built from names ten of them by hand, and every other scene in
		// `mono.engine/examples` was reachable from the client's command line and
		// from nowhere in the editor - including the three stress scenes v0.17
		// adds, which are exactly the ones somebody wants to press Play on and
		// watch the frame graph.
		//
		// The world is named after the file's stem, suffixed when that name is
		// already in the universe, and the scene arrives as a `Script` rather
		// than as geometry - see `InstallExampleScript`.
		//
		// **Structural, so it is for a stopped universe.** The snapshot Stop
		// restores was taken before the run began, so a world added during Play
		// would vanish on Stop. The caller is what refuses; this does not check.
		//
		// @param demo The staged script or authored world to add.
		// @return `false` when the world could not be created.
		bool AddExampleWorld(const engine::examples::DemoEntry &demo);

		// Forgets that the universe row or a world row was clicked.
		//
		// **One definition of "no root is selected", because there are two
		// fields and six places that mean it.** Every one of those places is
		// "something else has just been selected" - a range, an instance, a
		// gallery tile, a pipeline node - and two assignments in six places is
		// the drift `AGENTS.md` rule 2 names. `ClearSelection` calls this, so a
		// caller clearing the instance selection gets it for free.
		void ClearRootSelection();

		// Re-applies a world's settings and pushes the parts of them that live
		// outside the world.
		//
		// **`Universe::Reconfigure` is not enough on its own, and that is a
		// layer fact rather than an oversight.** `world` is at L4 and `physics`
		// at L8, so the physics rate is *stored* on the world and *applied* to
		// its store by whoever built it - this editor, in `PrepareWorldIn`.
		// Changing the number without pushing it leaves the world solving at the
		// old rate while every panel reports the new one, which is the worst
		// shape a setting can have.
		//
		// @param world    The world to re-configure.
		// @param settings What to become. `Name` is ignored - renaming is the
		//                 explorer's operation, because the registry is keyed on
		//                 it.
		void ApplyWorldSettings(WorldId world, const engine::world::WorldSettings &settings);

		// One row per shipped scene, each of which adds a world holding it.
		//
		// Submitted into whatever menu or popup is already open. The Demos
		// dropdown is these rows, and any other place that offers a demo world
		// draws them too rather than a second list read off the directory.
		//
		// The rows live in a scrolling child rather than directly in the menu.
		// There are more than forty scenes, an imgui menu that does not fit is
		// clamped rather than scrolled, and the entries past the bottom of the
		// screen would be unreachable.
		void DrawExampleSceneItems();

		// Marks every instance in a world as expanded in the explorer.
		//
		// **A request rather than a state, which is what `Expanded` already
		// is.** The set is consumed the first time the tree draws, so this says
		// "open these once" and imgui owns what is open from then on - a tree
		// that re-expanded every frame could not be collapsed.
		//
		// @param world The world whose instances to open.
		void ExpandWorldTree(WorldId world);

		// Opens the new world dialog with an available default name.
		void RequestNewWorld();

		// Adds an empty world to the universe.
		//
		// @param name What to call it.
		// @return The new world, or an invalid id when the name is taken.
		WorldId AddWorld(engine::core::Name name);

		// Removes a world and everything in it.
		//
		// **Never the last one**, for `UpdateWorldLifecycle`'s reason: a
		// universe with nothing in it is a game that has stopped without saying
		// so.
		//
		// @param world The world to remove.
		void RemoveWorld(WorldId world);

		// Creates one instance and selects it.
		//
		// @param world  Which world.
		// @param klass  What to create.
		// @param parent Where to put it, or a null entity for the root.
		// @return The new instance, or a null entity when the class is unknown.
		Entity InsertInstance(WorldId world, engine::ecs::ClassId klass, Entity parent);

		// Destroys everything selected, as one undoable edit.
		//
		// **One edit and not one per instance**, so undoing a multi-selection
		// delete brings all of it back rather than the last one.
		void DeleteSelection();
		// Destroys the specified instances without changing a later selection.
		void DeleteInstances(WorldId world, const std::vector<Entity> &instances);

		// Clones everything selected and selects the copies.
		void DuplicateSelection();
		// Duplicates the specified instances without replacing a later selection.
		void DuplicateInstances(WorldId world, const std::vector<Entity> &instances);

		// Opens a script in a tab, or focuses the tab it is already in.
		//
		// @param world    Which world it lives in.
		// @param instance The `Script` to open.
		// @param line     A 1-based line to put the caret on, or 0 to leave it.
		void OpenScriptTab(WorldId world, Entity instance, int line = 0);
		// Allocates an identity for one script tab lifetime.
		uint64_t AllocateFactoryTabIdentity();

		// Writes a tab's text back into its instance.
		//
		// **Into the instance rather than to disk**, because a script *is* the
		// game file's content - saving the game is what puts it on disk.
		//
		// @param tab The tab to save.
		// @return False if its source cannot be written.
		bool SaveScriptTab(OpenScript &tab);

		// Brings each open script tab up to date with a program its world now
		// holds, such as one a plugin set through `Source`. An unmodified buffer
		// takes the new text; one with unsaved edits keeps them and is marked
		// `ChangedOutside`. Runs once a frame, outside `Universe::Enter`.
		void FollowScriptSources();

		// Stages and opens a tab in the configured desktop editor, at 1-based
		// `line`, or at the tab's caret when `line` is 0.
		void OpenScriptExternally(OpenScript &tab, int line = 0);

		// Where staged external documents live: the preference, or `workspace`
		// beside the config folder.
		std::filesystem::path ExternalStagingRoot() const;

		// Keeps a tab and its staged file in step. A non-conflicting external
		// write is pulled into the tab, and saved into the world when the
		// preference asks; Studio edits are written out to the file. Force
		// checks disk at save and discard boundaries, even when the normal poll
		// is throttled. Returns false when an active external document cannot
		// be read.
		bool RefreshExternalScript(OpenScript &tab, bool force = false);

		// Closes a tab, discarding nothing - the text is already in the
		// instance if it was saved, and a tab is a view rather than a document.
		//
		// @param index Which tab.
		void CloseScriptTab(size_t index);

		// Removes all script tabs and their completion and hover state.
		void ClearScriptTabs();

		// Whether a history action is currently applying an editor edit.
		bool HistoryActionInProgress() const;

		// Whether a callback still borrows state a world lifecycle action replaces.
		bool WorldLifecycleBlocked() const;

		// Whether a recording can finish without interrupting an editor action.
		bool CanFinishRecording() const;

		// Finishes a recording and reconnects tabs when cancellation rebuilds
		// instances.
		bool FinishRecording(std::string_view identifier, FinishOperation operation);

		// Tracks open scripts before history can destroy their instances.
		void TrackScriptTabs();

		// Reconnects tabs to instances restored by history.
		void RebindScriptTabs();

		// --- running -----------------------------------------------------------

		// Puts one world into a mode, starting or stopping it as needed.
		//
		// **The transport, and it names a world because the transport does.**
		// Play with Viewport 2 focused runs the scene Viewport 2 is showing and
		// nothing else. Passing `Edit` stops that world and restores it.
		//
		// A demo of several worlds is the exception: its doorways lead to the
		// others, so they start with it as servers and stop with it.
		//
		// @param world The scene to change.
		// @param mode What it should be doing.
		void SetRunMode(WorldId world, RunMode mode);

		// Starts, as servers, the other worlds of the demo `world` belongs to.
		void RunDemoPartners(WorldId world);

		// Takes the snapshot Stop restores, and starts this world's runtime.
		//
		// @param world The scene to start.
		// @param mode Server-only or server-and-client.
		// @return `false` when the scene could not be written, which is a
		//         refusal to start rather than a run that cannot be undone.
		bool BeginRun(WorldId world, RunMode mode);

		// Releases host and device storage retained for one world, and everything on the
		// device that is filed under the world's name.
		//
		// Called before the world is destroyed so a grown particle pool returns
		// its memory when Stop, Remove World, or New Game ends its lifetime.
		//
		// @param world The world whose resident storage is no longer needed.
		void ReleaseWorldResidency(WorldId world);

		// Drops the editable mesh and image upload scopes of a store.
		//
		// @param identity The store's `Identity()`; zero does nothing.
		void ForgetEditableUploads(uint64_t identity);

		// Drops saved viewport poses for a world whose slot is being retired.
		void ForgetWorldViewportCameras(WorldId world);
		// Forgets world-bound editor actions without touching the world's store.
		void ForgetWorldEditingState(WorldId world);
		// Releases renderer targets, GUI compilation, and viewport state retained for
		// one world.
		void ReleaseWorldPresentation(WorldId world);

		// Stops one local play client after releasing its replica's residency.
		//
		// @param link The client link to stop. An idle link is ignored.
		void StopPlayLink(PlayLink &link);

		// Closes every panel pinned to a local play client's world.
		//
		// Called before that replica is destroyed so its generated split folds
		// away instead of becoming an empty panel following the server world.
		//
		// @param replica The client world about to be destroyed.
		void CloseClientViewports(WorldId replica);

		// Presents every world this one's portals look into.
		//
		// **A world builds its draw list when somebody presents it**, and until
		// this existed the only world presented for a panel was the one the
		// panel shows - so a cross-world portal looked into a scene whose list
		// was empty or was a photograph of whenever it was last on screen. The
		// far world renders itself here, in its own pass, and what crosses to
		// the panel is the picture rather than the work.
		//
		// Presents nothing when no portal in `shown` names another world, which
		// is every scene but the immersive-portal pair.
		//
		// @param shown        The world about to be drawn.
		void PresentPortalDestinations(WorldId shown);

		// Destroys this world's runtime and restores it from its snapshot.
		//
		// **The world is rebuilt rather than overwritten**, because
		// `ReadWorldDocument` creates a scene rather than restoring into one.
		// `Universe::Adopt` reuses the hole a destroy leaves, so the handle
		// survives - the same trick `RenameWorld` depends on, and the reason a
		// viewport pinned to this world still points at it afterwards.
		//
		// @param world The scene to stop. Not running is not an error.
		void EndRun(WorldId world);

		// Stops every running world. For shutdown, New Game and Open.
		void EndAllRuns();

		// Suspends the worlds that are not running, and wakes the ones that are.
		//
		// **Because `Universe::Tick` advances every world it holds.** A scene
		// left alone while another runs would settle its physics and fire its
		// heartbeats - running by any name an author would use. With nothing
		// running at all there is no tick, so everything goes back to active.
		void SyncWorldStates();

		// --- state ------------------------------------------------------------

		void Say(std::string text, engine::core::LogLevel level = engine::core::LogLevel::Info);
		// Records that the game differs from what is on disk.
		//
		// **Every path that edits the world calls this**, which is why it is a
		// method rather than a flag somebody sets: a missed call is a game that
		// closes without offering to save.
		void MarkModified();

		// The window title: the game's name, its path, and a marker when it is
		// modified.
		//
		// @return The title to set.
		std::string TitleText() const;

		// --- control -----------------------------------------------------------
		//
		// The Model Context Protocol surface. `engine/control/Server.hpp` carries
		// why it is a socket rather than stdio and why it only ever binds
		// loopback; `Control.cpp` here registers the rows an editor has and a
		// server does not.
		//
		// Every one of these runs on the editor's own thread, called from the
		// frame loop, because `Universe::Enter` aborts on a foreign one.

		// Binds the port, if `--mcp-port` asked for one, and fills the table.
		bool StartControl();

		// Answers everything the socket parked since the last frame.
		void PumpControl();

		// Installs this product's ordered permanent control hooks once.
		void EnableControlFeatures();
		// Activates the editor-owned control rows after the shared rows are
		// available.
		void ActivateControlHooks();
		// Starts the editor-owned data-factory host and registers its control
		// features.
		bool StartDataFactoryHost();
		// Rebuilds client-owned runtime state required before a restored factory
		// world is published.
		bool PrepareDataFactoryWorld(engine::world::Universe &universe, WorldId world, std::string &detail);

		// The editor's own tools, staged into its product hook.
		void RegisterControlTools(engine::control::HookRegistration &registration);

		// The `world` argument, defaulting to the active scene.
		WorldId ControlWorld(const nlohmann::json &arguments, std::string &failure);

		// Issues the front MCP screenshot request to the renderer once.
		void PrepareControlScreenshot();

		// Retires completed screenshots and releases a synthetic mouse press after
		// ImGui has drawn one frame with it held.
		void FinishControlAutomationFrame();

		// Whether a control client has asked for the frame graph.
		//
		// Mirrored from `ControlSurface.WantsProfiling()` rather than reusing
		// `ShowFrameGraph`, because that one is a *panel* - setting it would open
		// a window in an editor somebody is using, to answer a question asked
		// over a socket.
		bool ControlWantsProfile = false;

		// One file in a screenshot batch. Scene requests name a renderer slot;
		// Studio requests capture the complete host overlay.
		struct ControlScreenshot {
			// Destination, renderer slot, and complete-Studio capture mode.
			//@{
			std::filesystem::path Path;
			size_t Slot = 0;
			bool Studio = false;
			//@}
		};
		// Screenshot requests waiting for capture.
		std::deque<ControlScreenshot> ControlScreenshots;
		// Whether the front screenshot request has reached the renderer.
		bool ControlScreenshotIssued = false;

		// A click injected through SDL waits for pointer hover, a presented press,
		// and a presented release so tab bars receive the same sequence as a user
		// click.
		struct ControlClick {
			// Ordered stages of an injected click across presented frames.
			enum class Phase : uint8_t { Hover, Down, Release };
			// Screen position, SDL button, phase, and SDL press-observation state.
			//@{
			float X = 0.0f;
			float Y = 0.0f;
			uint8_t Button = 0;
			bool DownProcessed = false;
			Phase Current = Phase::Hover;
			//@}
		};
		// The synthetic click currently crossing the frame boundary.
		std::optional<ControlClick> PendingControlClick;

		// Where the last injected motion put the pointer. The next one takes its
		// relative motion from here, as a device reports it.
		std::optional<engine::core::Vector2> ControlPointer;

		// A key injected through SDL. Like a click, its release waits until a
		// presented ImGui frame has observed the press.
		struct ControlKey {
			// SDL scancode, keycode, modifiers, and press-observation state. Kept
			// as primitive fields so this public header does not expose SDL types.
			//@{
			uint32_t Scancode = 0;
			uint32_t Key = 0;
			uint16_t Modifiers = 0;
			bool DownProcessed = false;
			//@}
		};
		// Selected pending control key.
		std::optional<ControlKey> PendingControlKey;

		// Text storage must outlive the queued SDL event, whose payload is a
		// pointer. It is released after the event crosses the frame loop.
		struct ControlText {
			// Owned UTF-8 text whose storage remains valid until SDL consumes the
			// queued event.
			std::string Text;
			// Whether processed.
			bool Processed = false;
		};
		// Selected pending control text.
		std::optional<ControlText> PendingControlText;

		// What this editor was started with.
		Options Settings;

		// Where this editor fetches content from, in priority order.
		ContentSources Content;

		// Beside the binary with the layout ini and the keybinds, so a
		// launcher's working directory cannot move somebody's configuration.
		std::filesystem::path ContentSourcesPath;

		// What was configured, and what is remembered between sessions.
		//
		// **The file is the source and this is the copy the frame reads.** Every
		// field here is written back on the way out from whatever the interface
		// left it at, which is why the panel toggles are read off the live flags
		// rather than out of this - see `SaveConfiguration`.
		Preferences Prefs;

		// The durable provider route, active location and last written image.
		// MemoryStore deliberately has no file: it expires with this process.
		//@{
		std::unique_ptr<engine::world::DataStoreRouter> DataStorePersistence;
		std::string ActiveDataStoreLocation;
		std::vector<engine::world::SharedStoreEntry> SavedDataStoreEntries;
		std::string DataStoreError;
		std::string DataStoreBrowsePath;
		double NextDataStoreFlush = 0.0;
		bool DataStoreReady = false;
		//@}

		// The connection to Discord, or null when nothing is configured.
		//
		// **Held even while it is reporting nothing**, because the Preferences
		// page shows what it is doing and a null one has nothing to say. It is
		// made and unmade by `PumpDiscord` from `Prefs.Discord`.
		//
		// @since v0.17
		std::unique_ptr<discord::Link> DiscordLink;

		// When this editor started, as a unix epoch second, for the elapsed
		// timer Discord draws.
		//
		// **A wall clock read once at startup rather than per update.**
		// `discord::Link` takes monotonic seconds and Discord wants epoch ones;
		// this is the single place the two meet, and reading it repeatedly
		// would make the timer jump whenever the system clock was corrected.
		//
		// @since v0.17
		int64_t DiscordStartedUnixSeconds = 0;

		// Whether an edit on the Discord Presence page has settled and the link
		// has not been told yet.
		//
		// **Set when a field is left rather than when it changes**, and that
		// distinction is the whole reason this flag exists. `Prefs.Discord` is
		// also the preview's source, so it has to follow every keystroke; if
		// the link followed it too, typing an eighteen-digit application id
		// would open and fail seventeen connections on the way to the right
		// one, and Discord would rate-limit the eighteenth.
		//
		// @since v0.17
		bool DiscordSettled = false;

		// The last five games opened, most recent first. See `Config.hpp`.
		RecentProjects Recent;

		// The listener and the table. Held by value and started only when asked;
		// a server that was never started costs a thread that was never spawned.
		engine::control::Server ControlServer;
		engine::control::HookClient ControlHookClient;
		// What the control server exposes, and how it describes itself to
		// whatever connected.
		engine::control::Surface ControlSurface{
			"atomic-studio",
			"The editor of the atomic game engine, live. "
			"`engine_info` and `world_list` are the two "
			"worth calling first: the universe is the game and each "
			"world under it is a scene, which "
			"is the same mapping a script sees through `game` and "
			"`workspace`. Worlds run "
			"independently - `world_run` starts one without "
			"starting the rest, and stopping restores "
			"the snapshot taken when it started."
		};
		// Permanent product rows close while their editor-owned services still exist.
		std::vector<engine::control::HookLease> PermanentControlHooks;
		// Owns the editor-only rows while the control surface is available.
		engine::control::HookLease StudioControlHook;
		// Owns input automation while the Studio window accepts queued events.
		engine::control::HookLease StudioInputControlHook;
		// Owns the camera calibration row while the renderer and universe are
		// available.
		engine::control::HookLease StudioSceneRenderingHook;

		// The window and the things that draw into it.
		//
		// **Held by value and in this order**, because destruction runs
		// backwards: the clock and the interface go before the renderer, and the
		// renderer before the window it borrowed its device from.
		//@{
		SDL_Window *Window = nullptr;
		std::unique_ptr<client::AccessibilityAdapter> NativeAccessibility;
		std::unique_ptr<PlayedInputAdapter> PlayedInput;

		// Owned by `State`; see there.
		engine::render::Renderer &Renderer;

		// **What a `Material.Shader` name resolves to in the editor.** One per
		// editor rather than one per viewport, for `ShaderLibrary`'s reason: it
		// caches over process-wide names, and `Refresh` takes whichever world
		// the panel being drawn shows.
		engine::render::ShaderLibrary &Shaders;
		engine::core::Name LastPostProcessShader;
		engine::render::ShaderCompiler &ShaderInspector;
		engine::render::ShaderCompilation &InspectedShader;
		WorldId InspectedShaderWorld;
		Entity InspectedShaderEntity;
		uint32_t InspectedShaderRevision = 0;

		// **What an `EditableMesh` a script built converts into and uploads.**
		//
		// The editor had neither of these and drew neither: a `MeshPart` naming
		// `mesh.ContentId` resolved to a name nothing had ever registered, so
		// the part drew nothing at all - in the editor's viewport, in a Play
		// run and in the studio's own capture, while the same scene under
		// `client --script` was correct. Every scene built out of geometry a
		// script makes was invisible in the one program it is authored in, and
		// `StressMirrors.luau` - whose solid core is an `EditableMesh` - was a
		// shell of floating tiles there for the same reason.
		//
		// One per editor for `Shaders`' reason: the ledger of last-uploaded
		// revisions is process-wide state rather than world state.
		engine::render::EditableMeshUploader &EditableMeshes;

		// The identical ledger, for `EditableImage`.
		engine::render::EditableImageUploader &EditableImages;
		// Mesh attribute tiles lowered to data sources for live image graphs.
		engine::render::ImageGraphMeshUploader &ImageGraphMeshes;

		// The embedded Play client's live presentation choices. Edit mode ignores
		// them so authoring never hides content by accident.
		client::Options ClientSettings;
		bool ShowClientSettings = false;
		engine::render::OverlayImage Overlay;
		engine::render::InterfacePass &GameInterface;
		engine::core::Name GameInterfaceImageOwner;
		engine::core::Name GameInterfaceImageFallbackOwner;
		// The content namespace that holds a game interface's image: the shown
		// world for an editable image or an instance reference, then the world its
		// scene comes from, and the shared one for everything else.
		engine::core::Name GameImageOwner(
			const engine::core::Name &image, const engine::core::Name &shown, const engine::core::Name &visual
		) const;
		// Answers `ImageLabel.IsLoaded` for a world one of the panels is drawing.
		void RefreshGameImages(engine::world::WorldId world, engine::ecs::Store &store);
		engine::ui::Interface Interface;
		engine::render::ViewportFrames &ViewportImages;
		engine::core::FrameClock Clock;
		//@}

		// Held by pointer because a universe binds its driver thread on
		// construction, and that thread is decided in `Initialise` rather than
		// wherever this object was declared. Same reason `client::Client` holds
		// its own that way.
		std::unique_ptr<engine::world::Universe> Universe;
		// Weather audio opens only for a focused Play viewport with due thunder.
		std::unique_ptr<WeatherAudio> WeatherAudio_;
		// Pumps due weather events for the focused Play viewport or silences stale
		// playback.
		void PumpWeatherAudio();

		// Gives every open world the lengths of its sounds, and plays those of the
		// focused viewport's world while it runs.
		void PumpSounds();

		// Moves the videos of every world a viewport shows on by one frame, and
		// lets go of those nobody shows any more.
		void PumpVideos(double seconds);
		uint64_t VideoPass = 0;

		// Hands a world's new pictures to the renderer.
		//
		// @return Whether any texture changed.
		bool UploadVideos(const engine::ecs::Store &store);
		// Selected portal images.
		std::unique_ptr<engine::render::PortalImageHost> PortalImages;
		// Selected factory host.
		std::unique_ptr<DataFactoryHost> FactoryHost;

		// Undo and redo. Held the same way and for a narrower version of the
		// same reason: it binds to the universe above, so it cannot exist before
		// there is one to bind to.
		//
		// **Not world state**, per the note at the top of this file - see
		// `Commands.hpp` for why a log that travelled with a world would be
		// restored by Stop describing edits the restore had discarded.
		std::unique_ptr<CommandLog> Commands;

		// Every command this editor offers. Built by `RegisterOperators`.
		OperatorTable Operators;

		// Whether the palette is up, and what has been typed into it.
		//
		// **Not saved in the layout**, unlike a panel's open flag: a palette
		// that came back open on start-up would be a modal in front of the
		// window before anybody had asked for one.
		bool ShowPalette = false;

		// What has been typed into it.
		std::string PaletteQuery;

		// Which row the arrow keys have moved to. Reset whenever the query
		// changes, because the row that was second for one query is not
		// meaningfully the second for the next.
		int PaletteCursor = 0;

		// Ids of the commands the palette ran, most recent first, listed first
		// while the query is empty. For this run only.
		std::vector<std::string> PaletteRecent;

		// Every command the palette lists, built from the operator table, the
		// panels, the running plugins' dock widgets and the viewport toggles.
		// See `studio/CommandList.hpp`. The control surface lists the same.
		std::vector<EditorCommand> PaletteCommands();

		// The game's name and where it came from. An empty path is a game that
		// has never been saved, which is what makes Save fall through to Save
		// As rather than writing somewhere arbitrary.
		//@{
		engine::core::Name GameName;
		// A half-typed name is editor state. It becomes a `Name` only when the
		// field loses focus, so abandoned prefixes do not fill the intern table.
		std::string UniverseNameDraft;
		std::filesystem::path GamePath;
		bool Modified = false;
		engine::game::UniverseFileOptions &UniverseFileSettings;
		//@}

		// The world the viewport draws and the properties panel edits.
		WorldId Active;

		// What is selected, and which world an instance selection is in. The
		// universe and a world are editor selection rather than world state, so
		// they have their own fields and never enter a store.
		//
		// **`SelectedWorldRow` is not `SelectionWorld`, and the two are one
		// letter apart for a reason worth stating.** `SelectionWorld` says which
		// world the *instance* selection lives in and is meaningless on its own;
		// `SelectedWorldRow` says the person clicked the world row itself and
		// wants that world's settings. Both can be valid at once and mean
		// different things.
		//
		// The three are mutually exclusive as a *view*: `ClearRootSelection`
		// is what makes "an instance is selected" and "a root is selected" one
		// question rather than two flags that drift.
	  private:
		// Changes whenever the selection view changes.
		uint64_t SelectionChangeRevision = 0;

	  public:
		// Whether the universe root is selected.
		SelectionRootFlag UniverseSelected{&SelectionChangeRevision};
		// The selected world root, if any.
		SelectionWorldHandle SelectedWorldRow{&SelectionChangeRevision};
		// The world containing the selected instances.
		SelectionWorldHandle SelectionWorld{&SelectionChangeRevision};
		// The ordered instance selection.
		SelectionList Selection{&SelectionChangeRevision};

		// One record per world the explorer has drawn. See `WorldTree`.
		std::vector<WorldTree> Trees;

		// Worlds the explorer has been told to expand, by world index.
		//
		// **Apart from `WorldTree::Open` because the key spaces are
		// different.** A world is identified by a small index and an instance
		// by a 64-bit handle, and putting both in one set would have world 3
		// open whatever happened to be entity 3.
		std::vector<uint32_t> ExpandedWorlds;

		// The instance whose name is being typed in the tree, and what has been
		// typed so far.
		//
		// **The buffer is the editor's rather than the store's**, for the
		// reason every panel here reads the store every frame: a half-typed
		// name is not world state, and writing each keystroke through would put
		// one undo entry on the stack per character.
		//@{
		WorldId RenameInstanceWorld;
		Entity Renaming;
		std::string RenameBuffer;
		//@}

		// Whether the rename field still has to be given the keyboard.
		//
		// One frame's worth of request. imgui's `SetKeyboardFocusHere` applies
		// to the *next* item submitted, so it has to be asked for on the frame
		// the field first appears and not afterwards, or every frame steals
		// focus back and the caret can never be moved.
		bool RenameFocus = false;

		// A rename the context menu asked for.
		//
		// A `Pending*` like the rest: the menu is drawn inside `Universe::Enter`
		// and `BeginRename` enters the world to read the name it seeds with.
		//@{
		WorldId PendingRenameStartWorld;
		Entity PendingRenameStart;
		//@}

		// Where a shift-click measures its range from.
		//
		// The last row clicked without shift. Roblox's explorer works the same
		// way, and so does every file list: shift extends from the last plain
		// click rather than from whichever end of the selection is nearer.
		Entity SelectionAnchor;

		// Whether the explorer should open the path to the selection and scroll
		// to it, once.
		//
		// **Set by whatever selected from outside the panel** - a viewport
		// click, a Find result, an undo - and never by the tree itself, because
		// scrolling the row somebody just clicked on to the middle of the panel
		// moves the thing under their cursor.
		bool RevealSelection = false;

		// How many more frames the Worlds panel should ask for its dock tab.
		//
		// **A count rather than a flag, and one frame is not enough.** Focus is
		// an imgui operation that only means anything between `NewFrame` and
		// `Render`, so `NewGame` - reachable from a menu, a keybind or the
		// command line - has to leave a request behind. One frame's worth was
		// tried: on a first run the default layout is rebuilt during that same
		// frame, and `DockBuilderDockWindow` decides the tab order after the
		// focus request has already been spent, so the panel docked first wins
		// and the request is silently lost.
		//
		// A few frames outlast the rebuild and cost nothing afterwards - the
		// panel is already in front, so asking again changes nothing.
		int FocusWorlds = 0;

		// The scene's surface camera, when it has one.
		//
		// **What makes a mirror appear in the editor.** A `Camera` with a
		// `SurfaceSize` renders the world into a texture that a `Part` with a
		// matching `Surface` samples; the renderer only runs that pass when it
		// is handed a view, and the editor handed it nothing. Found per frame
		// rather than cached, because a script can create, move or delete the
		// camera at any point during a run. See `PresentWorld`.
		// Every surface camera the drawn world holds, rebuilt each frame. See
		// `client::CollectSurfaceViews`; a list assembled from what is in the
		// world is also what makes a deleted mirror stop being drawn.
		std::vector<engine::render::SurfaceView> &Surfaces;

		// Effects and lights collected from the presented world for this viewport.
		//@{
		// Boundary copies retained between frames. The stores own the source
		// rows; Studio owns only these one-frame snapshots, whose capacity stays
		// warm when a million-row scene is presented repeatedly.
		std::vector<engine::scene::DrawInstance> &DrawnInstances;
		// One retained particle frame per source world, keyed by world name and
		// never erased, so its layout revision keeps rising across Stop and Play.
		// A viewport that collects the authority and then a Play client keeps
		// both layouts instead of rebuilding one on every switch.
		// `DrawnParticles` is the frame this viewport's view reads; null draws none.
		std::unordered_map<engine::core::Name, engine::render::ParticleFrame> &ParticleFrames;
		// Edit-mode animation preview per world name: each track's last seen
		// authored row and its previewed copy. A track whose row changes, by a
		// plugin or an edit, restarts its preview from the new row.
		// `Authored` and `Preview`, defined in `src/EditorState.hpp`.
		struct PreviewedTrack;
		std::unordered_map<engine::core::Name, std::unordered_map<Entity, PreviewedTrack>> &AnimationPreviews;
		engine::render::ParticleFrame *DrawnParticles = nullptr;

		std::vector<engine::render::SceneLight> Lights;
		std::vector<uint32_t> FrozenVisibleRows;
		std::vector<engine::scene::DrawInstance> &FrozenVisibleInstances;
		//@}

		// The universe-authored rendering profiles. Worlds hold only the name
		// they select, so one graph edit reaches every world using that profile
		// and the game writer emits the library once.
		// arch-waiver ecs-copy: `client::Client`'s `RenderingProfiles` argument. The
		// library belongs to the universe and a world holds only the name it
		// selects, which is what makes one graph edit reach every world using it.
		engine::graph::PipelineSet RenderingProfiles;

		// Each world's selected runtime pipeline, keyed by world index.
		//
		// Absence requests installation on the next presentation. Saving a graph
		// erases its entry so the viewport cannot keep drawing a stale compiled
		// plan. A map is required because separate viewports may show separate
		// worlds whose authored pipeline names are identical.
		std::unordered_map<uint32_t, engine::core::Name> PipelineSelected;

		// The frame each of those was installed for, which a script can change
		// through `Lighting` at any time.
		std::unordered_map<uint32_t, engine::render::WorldFrame> PipelineRequested;

		// The seam between the editor's breakpoints and whoever edits them.
		struct BreakpointRuns;

		// One world's run, for as long as it is running.
		//
		// **A universe is a collection of scenes, so running is per scene.**
		// This replaced a single editor-wide `RunMode` plus a `Paused` flag plus
		// a one-world scope, and the three of them together could not express
		// the thing a studio with several viewports is for: run the server's
		// world, leave the client's in edit, and author one while the other
		// plays. A global mode forced every world into the same answer, so the
		// scene you were not looking at ran too - and Stop restored a snapshot
		// over both of them.
		//
		// A world with no record is being edited. That is the whole of the
		// "stopped" state: there is no `RunMode::Edit` record, because a record
		// exists precisely to hold what a run needs to be undone.
		//
		// @since v0.7
		struct WorldRun {
			// Which scene this is the run of.
			WorldId World;

			// The scene whose Play started this one too, or none for a run somebody
			// asked for. Stop on that scene stops this run with it.
			WorldId With;

			// Server-only or server-and-client. Never `Edit` - see above.
			RunMode Mode = RunMode::Server;

			// Whether the clock is stopped for this world alone.
			//
			// **Not a third mode, and the distinction is load-bearing.** The
			// mode decides which scripts run and what `IsServer` answers;
			// pausing changes neither. It stops this world's clock and leaves
			// its runtime, its connections and its snapshot alone, so
			// unpausing carries on rather than starting again.
			bool Paused = false;

			// The scene as it was when the run started, as a world document.
			//
			// **`WriteWorldDocument`, not `Universe::Save`.** The universe
			// snapshot is every world at once, which is exactly the thing that
			// made Stop restore scenes nobody had run. A document is one
			// scene's authored content, and it is the same call Duplicate and
			// Rename already make.
			std::string Snapshot;

			// Authored script identities in the snapshot, used to restore open tabs.
			std::vector<engine::game::InstanceDocumentIdentity> SnapshotIdentities;

			// Every instance in the snapshot with the handle it had, so Stop
			// gives each one still alive its own handle back.
			std::vector<engine::game::InstanceDocumentIdentity> SnapshotHandles;

			// A script identity follows history rebuilds during the run.
			struct SnapshotScript {
				// History identity of the script.
				EditId Tracked;
				// Instance number in the saved world document.
				uint32_t LocalId = 0;
			};
			// Authored scripts matched to their history identities.
			std::vector<SnapshotScript> SnapshotScripts;

			// An open tab can outlive a history clear while its instance is absent.
			struct SnapshotTab {
				// Original world portion of the tab's window identity.
				WorldId WindowWorld;
				// Original entity portion of the tab's window identity.
				Entity WindowInstance;
				// Instance number in the saved world document.
				uint32_t LocalId = 0;
			};
			// Open tabs matched to their snapshot instance.
			std::vector<SnapshotTab> SnapshotTabs;

			// The VM, for as long as the world runs.
			//
			// **Shared rather than unique**, because the heartbeat system
			// installed into the world's scheduler captures it - the same
			// arrangement `examples::LoadScene` uses, and for the same reason:
			// a script that connects to `RunService.Heartbeat` *is* the
			// simulation for what it built, so the VM has to outlive the call
			// that started it.
			std::shared_ptr<engine::script::Runtime> Runtime;

			// The client half, for a `Play` run only.
			//
			// **Null for `RunMode::Server`, and that is the difference between
			// the two modes made real.** Run is a dedicated server: there is no
			// client anywhere, so there is nothing to replicate to. Play is both
			// halves, which until this was a claim about which scripts ran
			// rather than something a viewport could show. See `PlayLink`.
			//
			// Held by pointer because `PlayLink` owns an `Authority` and a
			// `Replica`, neither of which is movable in the way a vector of
			// runs needs - and a run is moved whenever another one starts.
			//
			// **Several, because one client cannot show a disagreement.** The
			// bugs a play test is for - an entity that arrives on one client and
			// not another, a value that replicates late to the second joiner -
			// are invisible with a single replica, because there is nothing for
			// it to disagree *with*. Each entry is an independent client with
			// its own world, its own `Replica` and its own report; N is a loop
			// over the machinery one already needed.
			std::vector<std::unique_ptr<PlayLink>> Links;

			// Out of line, where `PlayLink` is complete, so this header can
			// name it without including it.
			//@{
			WorldRun();
			~WorldRun();
			WorldRun(WorldRun &&) noexcept;
			WorldRun &operator=(WorldRun &&) noexcept;
			//@}
		};

		// Every world currently running. Worlds absent from this are in edit.
		std::vector<WorldRun> Runs;

		// Reused by `Simulate` when every live play link is submitted as one
		// cross-scene replication batch.
		std::vector<PlayLink *> ActivePlayLinks;

		// The run a world belongs to, whether it is the authority or a replica.
		//
		// **`RunOf` answers for the authority alone**, because a run is recorded
		// against the scene it is a run of. A client view is a world in the same
		// universe with no record of its own, so a caller holding one - which is
		// every caller that starts from a viewport - needs this instead.
		//
		// @param world The world, or a replica of it.
		// @return The run, or null when that world is not part of one.
		WorldRun *RunOwning(WorldId world);

		// This world's run, or null when it is being edited.
		//
		// **The group is the const pair and nothing else.** It used to open
		// before `RunOwning` as well, so this block documented all three - and
		// `RunOwning`, which carries its own, ended up with two `@param world`
		// sections and no way to tell which described it.
		//
		// @param world The scene to ask about.
		// @return The record, or null.
		//@{
		WorldRun *RunOf(WorldId world);
		const WorldRun *RunOf(WorldId world) const;
		//@}

		// What a world is doing right now.
		//
		// **The replacement for reading `Mode`, and every old call site had to
		// answer a new question to use it: running *for which world*.** A menu
		// item that disabled itself during a run now disables itself during a
		// run *of the scene it would change*, which is the behaviour a studio
		// with independent scenes has to have.
		//
		// @param world The scene to ask about.
		// @return Its mode, or `Edit` when it is not running.
		RunMode ModeOf(WorldId world) const;

		// Whether a world is running at all.
		//
		// @param world The scene to ask about.
		// @return `true` when it has a run record.
		bool IsRunning(WorldId world) const;

		// Whether this authority or client replica is advancing right now.
		// Paused runs remain runs but do not receive the active selector marker.
		bool IsActivelyRunning(WorldId world) const;

		// Whether a world is a `Play` run's client view rather than a scene.
		//
		// **Asked by everything that treats a world as authored content**: the
		// worlds panel refuses to rename, remove, duplicate or export one, the
		// lifecycle never idle-closes one, and it is never written to a game
		// file. A replica is a *view of a run*, and it exists between Play and
		// Stop and at no other time.
		//
		// A linear scan over the runs, which is the same shape `RunOf` already
		// is and for the same reason: there is one run per scene being played
		// and a map would be a second place for that list to be wrong.
		//
		// @param world The scene to ask about.
		// @return `true` when some run owns it as a replica.
		bool IsReplicaWorld(WorldId world) const;

		// The world whose visual state backs a viewport.
		//
		// A local replica supplies its camera, input and interface, but its linked
		// authority owns the scene and effects uploaded to the shared renderer.
		// The authority can change while a link follows a teleport, so this is
		// resolved from the link rather than cached on the viewport.
		WorldId VisualWorldOf(WorldId world) const;

		// The scene the Run menu, the run keys and the palette act on: the
		// focused viewport's world, or the scene a Play client view belongs
		// to. The toolbar resolves the same world through `RunOwning`.
		WorldId RunScope();

		// Where an edit made in this world lands.
		//
		// **The question the explorer's tag and the properties badge both ask**,
		// and the reason it is not spelled `IsReplicaWorld` at those two call
		// sites: a panel wants to know what happens to the author's edit, not
		// which internal category the world falls into. Those are the same fact
		// today and the name that survives a second client-local case is this
		// one.
		//
		// @param world The scene to ask about.
		// @return `ClientLocal` for a run's client view, `Authoritative`
		//         otherwise - including for a world that does not exist, because
		//         an edit there fails rather than going somewhere surprising.
		EditAuthority AuthorityOf(WorldId world) const;

		// The run whose client view this world is, or null.
		//
		// @param world The scene to ask about.
		// @return The run that produced it, or null.
		const WorldRun *RunForReplica(WorldId world) const;

		// Whether a world's clock is stopped.
		//
		// @param world The scene to ask about.
		// @return `true` when it is running and paused.
		bool IsPaused(WorldId world) const;

		// Whether anything at all is running.
		//
		// **For the few places that genuinely mean the program rather than a
		// scene** - the window title, and the guard on saving a game file while
		// something is live. Everything else wants `ModeOf`.
		//
		// @return `true` when at least one world is running.
		bool AnyRunning() const;

		// The open script tabs, and which one is in front.
		//
		// **An index rather than a pointer**, because closing a tab moves the
		// rest - a pointer would outlive the element it named by exactly one
		// erase. -1 is no tab open.
		//@{
		std::vector<OpenScript> Scripts;
		uint64_t NextFactoryTabIdentity = 1;
		int ActiveScript = -1;
		// Frame on which the focused script consumed the Save shortcut.
		int ScriptSaveFrame = -1;
		// Frames left to bring an explicitly opened script editor to the front.
		// The count survives a dockspace rebuild, just like the worlds panel's
		// focus request.
		int FocusScripts = 0;
		// Frames left to dock the first script as a full tab over viewport one.
		// The viewport may not own a dock node on the frame the script opens.
		int DockFirstScript = 0;
		//@}

		// The completion popup: whether it is up, which row is chosen, and what
		// is in it.
		//
		// **One set for the panel rather than one per tab**, because only the
		// tab in front can be typed in - and a popup remembered against a tab
		// nobody is looking at would reopen on a caret that had moved.
		//
		// `Anchor` is where the word under the caret began, so accepting
		// replaces the prefix rather than appending to it. `Caret` is the
		// position the list was built for, which is how this tells "somebody
		// moved" from "nothing happened" without recomputing every frame.
		//
		// @since v0.14
		//@{
		bool ScriptPopupOpen = false;
		WorldId ScriptPopupWorld;
		Entity ScriptPopupInstance;
		int ScriptPopupChoice = 0;
		int ScriptPopupAnchor = -1;
		int ScriptPopupCaret = -1;
		std::vector<Completion> ScriptCompletions;

		// The call the caret is inside, refreshed with the completion list.
		//
		// @since v0.26
		std::optional<SignatureHelp> ScriptSignature;

		// The language the list was built against, kept so the popup's footer
		// can look a keyword's doc line up without re-resolving the tab's
		// container selector every frame.
		//
		// @since v0.17
		engine::script::Language ScriptPopupLanguage = engine::script::Language::Luau;

		// Whether the popup was built from the script or GLSL vocabulary.
		CompletionDomain ScriptPopupDomain = CompletionDomain::Script;
		//@}

		// The hover tooltip's cache: which occurrence of which word it was
		// last built for, in which script, and what it says.
		//
		// **Keyed rather than rebuilt per frame**, because building it walks
		// the tab's siblings inside `Universe::Enter` and a tooltip rests on
		// one word for many frames. The anchor keeps two occurrences of one
		// spelling apart - assignment following can answer differently for
		// each - and the world and instance keep scripts in different worlds
		// from serving each other's answer. Empty text with a non-empty word is a
		// remembered "nothing to say", which is what stops the walk repeating
		// every frame over a word the editor does not know.
		//
		// @since v0.17
		//@{
		std::string ScriptHoverWord;
		std::string ScriptHoverText;
		int ScriptHoverAnchor = -1;
		WorldId ScriptHoverWorld;
		Entity ScriptHoverInstance;
		//@}

		// Scratch for the minimap's per-line runs, reused so drawing a few
		// hundred visible lines does not allocate per line per frame.
		//
		// @since v0.17
		std::vector<MinimapRun> ScriptMinimapRuns;

		// How much bigger the code is drawn than the interface around it.
		//
		// **One zoom for the panel rather than one per tab.** Somebody who
		// wants larger code wants it in every script they open, and a
		// per-tab zoom is a setting that appears to reset itself every time
		// they switch file.
		float ScriptZoom = 1.0f;

		// The same, for the output panel.
		//
		// **Its own number rather than the script editor's.** They are read in
		// different situations - code somebody is writing, and a log somebody
		// is squinting at - and one setting would mean making a stack trace
		// legible also made every script enormous.
		//
		// @since v0.13
		float OutputZoom = 1.0f;

		// The selected span of the output, as the serials at each end.
		//
		// **An anchor and a head rather than a first and a last**, so a drag
		// that goes upwards selects what it crosses rather than nothing: the
		// anchor is where the mouse went down and the head is where it is now,
		// and either may be the larger.
		//
		// Equal and zero means nothing is selected, which is safe because a
		// serial is never zero.
		//
		// @since v0.13
		//@{
		uint64_t OutputAnchor = 0;
		uint64_t OutputHead = 0;
		//@}

		// What the next line's serial will be. Never zero.
		uint64_t NextOutputSerial = 1;

		// The output panel's lines, oldest first.
		//
		// A deque because it is trimmed from the front at `OUTPUT_LIMIT` and
		// appended at the back, which is the one shape a vector is bad at.
		std::deque<Message> Output;

		// Messages are immutable after append. Serial bounds invalidate this owned
		// display index after append, front trimming or Clear.
		struct OutputDisplay {
			// One filtered message with its cached vertical placement and height.
			struct Row {
				// Index into the output deque for the message this row displays.
				size_t MessageIndex = 0;
				// Row's vertical offset from the start of the panel.
				float Offset = 0;
				// Text extent measured with the active output font.
				float Height = 0;
			};
			// Visible rows after applying the level toggles and text filter.
			std::vector<Row> Rows;
			// Text filter used to build `Rows`.
			std::string Filter;
			// Serial of the first output message when `Rows` was built.
			uint64_t First = 0;
			// Serial of the last output message when `Rows` was built.
			uint64_t Last = 0;
			// Output message count when `Rows` was built.
			size_t Count = 0;
			// Font identity used to measure the displayed rows.
			const void *Font = nullptr;
			// Font bake used to measure the displayed rows.
			uint32_t FontBake = 0;
			// Font size used to measure the displayed rows.
			float FontSize = 0;
			// Vertical spacing used between displayed rows.
			float Spacing = 0;
			// Total vertical extent of the displayed rows.
			float TotalHeight = 0;
			// Screen-space origin used to place rows after scrolling.
			float LayoutOrigin = 0;
			// Widest displayed row, used to size the content region.
			float MaximumWidth = 0;
			// Whether row offsets and total height are current for `LayoutOrigin`.
			bool LayoutReady = false;
			// Level toggles used to build `Rows`.
			uint8_t Levels = 0;
			// Whether `Rows` matches the current output and display settings.
			bool Ready = false;
		};
		// Owned display index for the retained Output messages.
		OutputDisplay OutputRows;

		// The engine log, teed into that panel. See `PanelSink` in `Editor.cpp`:
		// a script's `print` and the error that stopped it are the two things an
		// author actually wants there, and both arrive through the logger rather
		// than through this class.
		std::shared_ptr<class PanelSink> Sink;

		// --- the viewport ------------------------------------------------------

		// Prepares the world camera for a panel, or a temporary eye when a
		// different world's scene is being presented through this panel.
		//
		// @param viewport 0 is the main panel, 1..`Extras.size()` the others.
		// @param world    The world this panel is showing.
		// @param eye      Where the panel is looking from.
		// @param lens     Its field of view and clip planes.
		// @param follow   The instance being looked through, or null. Its camera
		//                 is followed rather than driven, so dragging its
		//                 `CFrame` in the properties panel is not fought.
		// @param temporary Whether this is a borrowed cross-world eye.
		void EnsureViewerCamera(
			size_t viewport,
			WorldId world,
			const engine::core::CFrame &eye,
			const engine::scene::Camera &lens,
			Entity follow,
			bool temporary = false
		);

		// Releases a panel's reference and destroys any borrowed presentation eye.
		//
		// @param viewport Which panel.
		void ReleaseViewerCamera(size_t viewport);

		// A `Camera` instance the main viewport looks through, or null.
		//
		// Looking through a camera follows its placement and lens. Right-dragging
		// returns the panel to its free view.
		Entity FollowCamera;

		// The main viewport's eye.
		//
		// **Yaw and pitch are kept beside the frame rather than derived from
		// it.** Recovering them from a rotation is ambiguous at the poles, and
		// the pitch clamp needs an angle it can compare - which is why the
		// camera never rolls.
		//@{
		engine::core::CFrame CameraFrame;
		float CameraYaw = 0.0f;
		float CameraPitch = 0.0f;
		float CameraSpeed = 24.0f;
		ViewportCameraMemory CameraMemory;
		ViewportDiagnostics MainViewportDiagnostics;
		ViewportFlatness MainViewportFlatness;
		//@}

		// How big a texture the world is drawn into, from the main viewport
		// panel's content rectangle. See `render::SceneTarget`. Every other
		// panel keeps its own in `ViewportState::Target`.
		//
		// **Separate targets rather than one shared**, because the two panels
		// are different sizes: a single target would be reallocated twice a
		// frame as each asked for its own dimensions.
		engine::render::SceneTarget WorldTarget;
		// Editor-only GUI preview settings for the main viewport.
		GuiPreviewSettings MainGuiPreview;

		// What a viewport panel is looking at, and from where.
		//
		// Each panel keeps its own inspection pose. Panels prepare their world's
		// camera in turn when they present.
		struct ViewportState {
			// Editor-only GUI preview settings for this panel.
			GuiPreviewSettings GuiPreview;
			// Which world it draws, or invalid to follow the active one.
			WorldId World;

			// The texture this panel's world is drawn into.
			engine::render::SceneTarget Target;

			// This panel's own eye, for the main viewport's reason.
			//@{
			engine::core::CFrame Frame;
			float Yaw = 0.0f;
			float Pitch = 0.0f;
			float Speed = 24.0f;
			ViewportCameraMemory CameraMemory;
			ViewportDiagnostics Diagnostics;
			ViewportFlatness Flatness;
			//@}

			// What the pointer is doing to this panel.
			//
			// A drag holds `Active` or `Panning` until the button is released
			// even when the pointer leaves - a look that stopped at the edge
			// would be unusable exactly when somebody is turning quickly.
			//@{
			bool Hovered = false;
			bool Active = false;
			bool Panning = false;
			//@}

			// Whether the panel exists at all.
			bool Open = false;
			// Restore this panel after the View menu hides all panels.
			bool HiddenByViewMenu = false;

			// Whether its first picture waits for the next frame. A new client's
			// world and the textures of its view are each a long frame alone.
			bool FirstPictureWaits = false;

			// The panel this one should split beside on its next `Begin`, plus one,
			// or zero when no split is pending.
			//
			// **The panel index rather than its dock id**, because Play creates all
			// client panels before imgui draws any of them. The second client's
			// source dock therefore does not exist until the first client panel has
			// begun. Keeping the source lets `DrawViewport` resolve that dependency
			// when the dock node is real.
			size_t SplitBeside = 0;

			// The panel whose dock this one should join as a tab on its next `Begin`,
			// plus one, or zero. An index for `SplitBeside`'s reason. A run's second
			// client uses it: a split each leaves every view too narrow to read.
			size_t TabBeside = 0;

			// Whether a place asked for above has not been given yet.
			bool AwaitsDock() const {
				return SplitBeside != 0 || TabBeside != 0;
			}

			// A dock node this panel should join on its next `Begin`, or zero.
			//
			// **Applied once and cleared**, because `SetNextWindowDockID` with
			// `Always` every frame is a panel nobody can drag out of its node.
			// It exists so a viewport opened from another's tab strip arrives as
			// a tab beside it rather than as a floating window over the scene.
			unsigned DockInto = 0;

			// Whether this panel has already been undocked since it closed.
			//
			// **So the undock happens once and not every frame.** A closed panel
			// is still visited by `DrawViewport`, and re-docking it to nothing on
			// every one of those frames would fight a person dragging its tab
			// back in from the saved layout. Cleared the moment it reopens.
			bool Undocked = false;

			// A `Camera` instance this view looks through, or null for the free
			// camera. See `Editor::FollowCamera`.
			Entity Follow;

			// The imgui window title, which is also its identity.
			//
			// **Owned rather than pointed at a literal, because the panels are
			// made on demand now.** imgui keys a window - and the saved layout
			// keys its dock node - on this string, so it has to outlive the
			// `Begin` call and it has to be the same text every session for the
			// same panel. Derived from the index in `ResizeViewports` and never
			// changed afterwards, which is what makes both true.
			std::string Title;
		};

		// Where `ViewportIdentity` builds its answer. One buffer because the
		// only callers use the result immediately.
		std::string ViewportIdentityScratch;

		// What one viewport panel handed the overlay pass this frame.
		//
		// **The overlay is deferred rather than drawn where the panel is, and
		// the frame order is why.** `DrawViewport` runs at the top of
		// `DrawInterface`; `DriveCamera` runs near the bottom, because it needs
		// the hover and active state the viewport's `InvisibleButton` produces;
		// and `PresentWorld` renders the world *after* the whole imgui frame,
		// with the camera `DriveCamera` just set.
		//
		// So an overlay projected while the panel drew is one `DriveCamera`
		// behind the pixels it sits on, and the grid swims against the ground
		// whenever the camera moves. Keeping the panel's draw list and appending
		// to it after `DriveCamera` - still inside the same imgui frame - costs
		// nothing and removes the lag rather than sharing it.
		//
		// @since v0.7
		struct OverlaySlot {
			// The panel's own draw list, valid for the rest of this frame.
			struct ImDrawList *List = nullptr;

			// The panel-space rectangle the world image occupies, in screen
			// coordinates because that is what a draw list takes.
			//@{
			float X = 0.0f;
			float Y = 0.0f;
			float Width = 0.0f;
			float Height = 0.0f;
			//@}

			// Pixel extent of the target that produced this displayed image. The
			// label's area metric uses it, while its draw coordinates use the panel
			// rectangle above.
			//@{
			uint32_t RenderWidth = 0;
			uint32_t RenderHeight = 0;
			//@}

			// Whether this panel drew at all this frame. A closed panel returns
			// early and leaves this false.
			bool Drawn = false;

			// The camera this panel's texture was last *rendered* with.
			//
			// **Not the camera it is looking through now, and the difference is
			// the misaligned selection box.** `Renderer::Render` owns the whole
			// frame, so the studio draws one panel per frame and round-robins;
			// a panel that did not have its turn is showing a texture from an
			// earlier frame. The overlay is drawn on top of that texture every
			// frame, and projecting it from the live camera aimed it at a
			// picture that was never taken - at 90 degrees a second on a
			// 1600-pixel panel, about 26 pixels of skew on every frame the panel
			// did not draw.
			//
			// Written by `PresentWorld` for the panel it renders, read by
			// `ProjectionFor` for every panel. `Presented` stays false until the
			// first render, where falling back to the live camera is right
			// because there is no texture to disagree with.
			//@{
			engine::core::CFrame PresentedFrame;
			// arch-waiver ecs-copy: the lens of a picture already taken, which the live
			// camera has moved on from.
			engine::scene::Camera PresentedLens;
			engine::world::WorldId PresentedWorld;
			bool Presented = false;
			//@}

			// The pointer as `DrawViewportGui` saw it this frame, read by
			// `FeedPluginPointers` once every panel has drawn: whether it is
			// over this panel, where in the panel's GUI canvas, that canvas's
			// size, and the eye and lens the panel drew from.
			//@{
			bool PointerInside = false;
			float PointerX = 0.0f;
			float PointerY = 0.0f;
			float CanvasWidth = 0.0f;
			float CanvasHeight = 0.0f;
			engine::core::CFrame PointerEye;
			// arch-waiver ecs-copy: what this panel drew with, read once later in the frame.
			engine::scene::Camera PointerLens;
			//@}

			// Drop frame-local draw state while keeping the last rendered camera.
			void ClearFrame() {
				List = nullptr;
				X = Y = Width = Height = 0.0f;
				RenderWidth = RenderHeight = 0;
				Drawn = false;
				PointerInside = false;
			}
		};

		// How many extra panels a fresh editor starts with, beyond the main one.
		//
		// Extra panels are created on demand by `AddViewport`.
		static constexpr size_t DEFAULT_EXTRA_VIEWPORTS = 0;

		// **The slot the asset preview owns, past every viewport panel.**
		// Sharing one with a viewport would make the preview and that panel
		// overwrite each other's texture - `PresentWorld` keeps a slot per panel
		// precisely so two things of different sizes do not reallocate one
		// target twice a frame.
		//
		// **It moves when a viewport is added, and that is harmless.** The new
		// panel takes the slot the preview was using and resizes it on its first
		// frame; the preview allocates its own on the next hover. Nothing leaks
		// - the renderer owns every slot and releases the lot at shutdown.
		//
		// @return A slot index no viewport panel uses.
		size_t PreviewSlot() const {
			return 1 + Extras.size();
		}

		// The extra panels, whether or not they are open. The main one is the
		// fields above, which predate them and which every other panel reads.
		//
		// **Grown rather than fixed, so a universe of subareas can be watched at
		// once.** This was an array of three, because the panels are windows
		// imgui remembers by title and a title had to exist before the layout
		// could name it - which `ViewportState::Title` now supplies per panel.
		// The frame rate divides by the number of *open* panels, so the cost of
		// the fourth is the same as the cost of the second and it is the person
		// opening them who decides to pay it. See `PresentWorld`.
		std::vector<ViewportState> Extras;

		// The world camera, or a temporary eye for a cross-world presentation.
		struct ViewerCamera {
			// Entity handles are only meaningful within their world.
			//@{
			WorldId World;
			Entity Instance;
			bool Temporary = false;
			//@}
		};

		// Indexed by viewport slot: 0 is the main panel, 1.. are the
		// extras, so a panel index is a subscript rather than a branch.
		std::vector<ViewerCamera> Viewers;

		// Each panel's free camera ride through wormhole mouths in `World`,
		// indexed like `Viewers`. Apart from them because a viewer camera is
		// released and remade while the eye flies on.
		// A `World` and its `Ride`, defined in `src/EditorState.hpp`.
		struct FreeEye;
		std::vector<FreeEye> &FreeEyes;

		// What each panel handed this frame's overlay pass. Cleared as each
		// panel draws, so a closed one contributes nothing.
		std::vector<OverlaySlot> Overlays;

		// The game's own UI, compiled per panel and kept between frames.
		//
		// **One per panel and not one per editor**, because a panel is a canvas:
		// two viewports showing the same world at different sizes resolve every
		// `UDim2` differently, and a shared compile would give whichever panel
		// drew second the other one's rectangles.
		//
		// Kept across frames deliberately - that is the whole of what
		// `gui::Compiled` is for. A fresh one per frame would compute a
		// signature, find nothing to compare it against and rebuild every time.
		std::vector<engine::gui::Compiled> GuiLists;

		// The particles in each of those lists, as last drawn.
		std::vector<engine::effects::InterfaceParticleFrame> GuiParticles;

		// The retained scene, game UI, host UI, and geometry signatures for each
		// viewport. A turn in the round robin can update one image without
		// invalidating the other layers or the other panels.
		std::vector<engine::render::PresentationDamageTracker> ViewportPresentations;
		// See `ScenePresentationState::LastBesideRows`, one for each viewport.
		std::vector<uint64_t> ViewportSignedBesideRows;
		// Particle-layer visibility retained independently for each viewport.
		std::vector<engine::render::ParticleLayerVisibility> ViewportParticleVisibility;

		// Renderer-owned mesh, texture, shader, and editable content revision.
		// Included in every viewport's scene signature so an arrival refreshes
		// each panel on its own next round-robin turn.
		uint64_t VisualResourceRevision = 0;

		// The hover and press state behind those lists, per panel for the same
		// reason. Editor state, not world state: nobody replicates where a
		// mouse is.
		std::vector<engine::gui::Router> GuiRouters;
		// Routes pointer input to adornment geometry for each viewport.
		std::vector<engine::render::AdornmentPointerRouter> AdornmentRouters;

		// The world each viewport router was last allowed to address. A router
		// remembers a press across frames, so moving a panel to another world must
		// discard that gesture before matching entity ids can target the new UI.
		std::vector<WorldId> GuiRouterWorlds;

		// The panel each edit world's plugin overlays last belonged to: the
		// last one the pointer was over. See `PluginOverlayViewport`.
		std::vector<std::pair<WorldId, size_t>> PluginOverlayPanels;

		// A click in a viewport, waiting to be turned into a selection.
		//
		// A `Pending*` like every other action a panel offers, for the reason
		// the group of them gives: picking enters a store, and a panel draws
		// from inside `Universe::Enter` and acts from outside it.
		//
		// @since v0.7
		struct PendingPickAction {
			// Which panel the click was in, and where in it.
			//@{
			size_t Viewport = 0;
			float X = 0.0f;
			float Y = 0.0f;
			//@}

			// Whether to add to the selection rather than replace it.
			bool Add = false;

			// Whether there is a click waiting at all.
			//
			// **Separate from the coordinates, because (0, 0) is a real
			// place.** A sentinel position would make the top-left corner
			// unclickable.
			bool Wanted = false;
		};

		// The click waiting to become a selection, if any.
		PendingPickAction PendingPick;

		// One direct manipulation of a GUI rectangle. The authored UDim2 values
		// are captured on grab, while Resolved supplies only the canvas-space
		// feedback rectangle.
		struct GuiCanvasDrag {
			// World containing the manipulated GUI instance.
			WorldId World;
			// Store incarnation captured at the start of the drag.
			uint64_t StoreIdentity = 0;
			// Manipulated GUI instance.
			Entity Instance;
			// Viewport where the drag began.
			size_t Viewport = 0;
			// Current authored position.
			engine::core::UDim2 Position;
			// Current authored size.
			engine::core::UDim2 Size;
			// Position captured when the drag began.
			engine::core::UDim2 BeforePosition;
			// Size captured when the drag began.
			engine::core::UDim2 BeforeSize;
			// Whether the drag resizes instead of moves.
			bool Resize = false;
			// Whether the drag changed position or size.
			bool Moved = false;
		};

		// Active direct manipulation of a GUI rectangle.
		GuiCanvasDrag GuiDragging;

		// A held canvas drag is written by `DrawViewportGui` before its layout.
		// This carries the release, which records one undo step for Position or
		// Size, and the restores of a drag that lost its viewport or selection.
		struct PendingGuiCanvasEdit {
			// World containing the edited GUI instance.
			WorldId World;
			// Store incarnation where this edit originated.
			uint64_t StoreIdentity = 0;
			// Edited GUI instance.
			Entity Instance;
			// Requested authored position.
			engine::core::UDim2 Position;
			// Requested authored size.
			engine::core::UDim2 Size;
			// Position before the drag.
			engine::core::UDim2 BeforePosition;
			// Size before the drag.
			engine::core::UDim2 BeforeSize;
			// Whether the edit resizes instead of moves.
			bool Resize = false;
			// Whether this update completes the grouped undo command.
			bool Commit = false;
			// Whether an edit awaits application outside Universe::Enter.
			bool Wanted = false;
		};

		// Pending GUI edit applied by `ApplyPendingActions`.
		PendingGuiCanvasEdit PendingGuiEdit;

		// An Alt-click waiting to place the editor's 3D cursor after projection
		// data is available.
		struct PendingCursorAction {
			// Viewport location and whether an action is pending.
			//@{
			size_t Viewport = 0;
			float X = 0.0f;
			float Y = 0.0f;
			bool Wanted = false;
			//@}
		};

		// The queued cursor placement and its current world position.
		//@{
		PendingCursorAction PendingCursor;
		engine::core::Vector3 CursorPosition;
		//@}

		// A selection rectangle begun on empty viewport space. Starting on a
		// part remains Select's direct surface move.
		struct BoxSelectionAction {
			// Lifecycle, viewport rectangle, and additive-selection mode.
			//@{
			bool Active = false;
			size_t Viewport = 0;
			glm::vec2 Start{0.0f};
			glm::vec2 Current{0.0f};
			bool Add = false;
			//@}
		};

		// The active or most recently completed viewport box selection.
		BoxSelectionAction BoxSelection;

		// Which manipulator the viewport is offering.
		//
		// **A mode rather than three gizmos drawn at once.** Studio and every
		// other editor does it this way for one reason: three sets of handles
		// over one object is a target nobody can hit, because the ones you are
		// not using are in front of the one you are.
		//
		// @since v0.7
		enum class ToolMode : uint8_t {
			// Leaves viewport presses for the running game's interface. Studio
			// does not select, drag, or offer handles in this mode.
			None,

			// No handles. A click selects and nothing else, which is what you
			// want while placing the camera or reading a scene.
			Select,

			// Drag an axis to move along it.
			Move,

			// Drag a ring to turn about its axis.
			Rotate,

			// Drag an axis to grow along it.
			Scale,

			// Paint with what the Foliage panel is set to. It selects nothing.
			Brush,

			// The same with the Terrain panel.
			Sculpt,
			// Drag over a surface to paint the mask the Surface Masks panel holds.
			PaintMask,
		};

		// Which manipulator is offered right now.
		ToolMode CurrentTool = ToolMode::Select;

		// Which faces a scale drag moves. See `studio::ScaleSide`.
		//
		// **Mirrors `Prefs.Sides`, like the snap fields beside it**, and for the
		// same reason the root `AGENTS.md` gives: the frame reads this and the
		// file is written from it on the way out.
		//
		// @since v0.13
		ScaleSide ScaleSides = ScaleSide::Side;

		// Snap steps, and whether they are on.
		//
		// **Off by default.** Snapping is a constraint somebody turns on for a
		// job, and an editor that quietly rounded every drag would be an editor
		// that cannot place anything where it was asked to.
		//@{
		bool SnapEnabled = false;
		float SnapDistance = 1.0f;
		float SnapDegrees = 15.0f;
		//@}

		// Whether the handles edit the pivot rather than the placement.
		//
		// **A mode over the same handles, which is Roblox's "Edit Pivot" and is
		// the right shape.** A pivot is a `CFrame` in the part's own space, so
		// moving one is the same drag arithmetic pointed at `PivotOffset`
		// instead of at `Transform::Frame` - a second set of gizmos would be a
		// second set of handles over one object, which the `ToolMode` comment
		// above already rules out for the same reason.
		//
		// **The part does not move while this is on.** That is the whole point:
		// a door whose hinge is in the wrong place is fixed by moving the hinge,
		// and an editor that moved the door with it would leave the author
		// exactly where they started.
		//
		// @since v0.12
		bool PivotEditing = false;

		// Puts every selected instance's pivot back at its centre.
		//
		// **A button rather than typing zeroes into three fields**, which is
		// what it replaced: `PivotOffset` is a `CFrame` and the properties panel
		// spells it as a position and an orientation, so undoing a pivot edit by
		// hand is six numbers and a chance to get one wrong.
		//
		// Recorded as one command, so it undoes in one press.
		void ResetSelectionPivot();

		// Sets a boolean property on everything selected.
		//
		// **One function for `Anchored` and `Locked`**, because the two toolbar
		// buttons differ only in the name they write - and a second copy of "walk
		// the selection, write a bool, record a command" is the duplicate that
		// drifts the first time one of them learns about mixed selections.
		//
		// @param property What to write.
		// @param value    What to write to it.
		// @param label    What the undo entry is called.
		void SetSelectionFlag(const char *property, bool value, const char *label);

		// Whether every selected instance already reads `true` for a property.
		//
		// **Used to decide what a toggle button does next.** A mixed selection
		// answers `false`, so the first press turns everything on rather than
		// half of it off - which is what a person pressing one button means.
		//
		// @param property What to read.
		// @return `true` when everything selected has it set.
		bool SelectionFlag(const char *property) const;

		// The native controls rendered from Default Studio's descriptors.
		//
		// Each call draws only `DrawingBuiltinTool`, so every visible control has
		// its own movable cell while the behavior stays in the editor layer that
		// owns its state.
		//@{
		void DrawHomeTools();
		void DrawModelTools();
		void DrawScriptTools();
		void DrawViewTools();
		void DrawTransportTools();
		//@}

		// A button that runs a registered command, greyed with its reason.
		//
		// @param id    Which command.
		// @param label What the button says.
		void OperatorButton(Action id, const char *label);

		// A translate gizmo, mid-drag.
		//
		// **One command per drag, not one per frame.** A drag that recorded on
		// every frame it moved would fill the undo stack with a hundred entries
		// describing one motion, and reaching back past it would take a hundred
		// presses. The `Before` frames are captured on grab and the command is
		// recorded on release.
		//
		// @since v0.7
		struct GizmoDrag {
			// Which axis is held: 0 is X, 1 is Y, 2 is Z. Negative is none.
			int Axis = -1;

			// Which panel the drag started in, so turning to another viewport
			// mid-drag does not retarget it.
			size_t Viewport = 0;
			// World whose instances were captured when the drag began.
			WorldId World;
			// Store incarnation, so a rebuilt world cannot receive stale writes.
			uint64_t StoreIdentity = 0;
			// Selection captured at grab, used to detect a change during the drag.
			std::vector<Entity> Selection;

			// Where along the axis the cursor was when it was grabbed. The
			// difference from this is the translation, which is what stops the
			// selection jumping to the cursor on the first frame.
			float Grabbed = 0.0f;

			// Where the selection was before any of this, for the undo entry
			// and for applying an absolute rather than accumulated delta.
			//@{
			std::vector<engine::core::CFrame> Before;
			std::vector<Entity> Instances;
			//@}

			// The half-extents before the drag, for a scale. Parallel to
			// `Instances`; an entry is zero for anything with no `Bounds`.
			std::vector<engine::core::Vector3> BeforeSize;

			// The pivot offsets before the drag, for a pivot edit. Parallel to
			// `Instances`; the identity for anything with no `Pivot`.
			//
			// **Captured on grab like the frames beside it**, and for the same
			// reason: a pivot edit applies an absolute delta from where things
			// were, so accumulating onto the live value would drift by one
			// frame's rounding every frame.
			std::vector<engine::core::CFrame> BeforePivot;

			// Whether this drag is editing pivots rather than placements.
			//
			// Captured on grab rather than read live, exactly as `Mode` is:
			// leaving the mode mid-drag must not turn a pivot edit into a move
			// halfway through it.
			bool Pivots = false;

			// Which manipulation this drag is. Captured on grab rather than
			// read live, so changing tool mid-drag cannot turn a move into a
			// rotation halfway through it.
			ToolMode Mode = ToolMode::Move;

			// Which faces this scale drag moves. Captured on grab for the same
			// reason `Mode` is.
			//
			// @since v0.13
			ScaleSide Sides = ScaleSide::Side;

			// Which end of the axis was grabbed: `1` for the positive arm and
			// `-1` for the negative one.
			//
			// **It decides which face grows and nothing else.** A move drag
			// measures along the axis either way, so both arms move the
			// selection identically and the sign only lights the right one; a
			// scale drag in `ScaleSide::Side` has to know which face was taken
			// hold of, because that is the one that is meant to move.
			//
			// @since v0.13
			int Sign = 1;

			// Where the selection was centred when the drag began.
			//
			// **The whole drag is measured from here, and it is not the live
			// centre.** `Grabbed` is a distance along the axis from the centre
			// at grab time; reading the centre live means it has already moved
			// by the delta being applied, so the next frame measures a delta of
			// zero, puts everything back, and the frame after that measures the
			// full delta again. That is a part flickering between where it was
			// and where it is being dragged to - visible, reported, and fixed
			// by capturing this.
			//
			// The handles are still *drawn* at the live centre, because a
			// manipulator that stayed behind while the part moved would be a
			// second thing that looks broken.
			//
			// @since v0.13
			engine::core::Vector3 Centre;

			// Where on the rotation plane the drag began, for a rotate.
			engine::core::Vector3 GrabbedPoint;

			// Whether anything actually moved. A click on a handle that never
			// dragged is not an edit and must not reach the log.
			// Whether the drag actually moved anything, so a click that grabbed
			// a handle and released without moving records no command.
			bool Moved = false;
		};

		// The drag in flight, if any.
		GizmoDrag Dragging;

		// A selection being carried across the surfaces under the cursor.
		//
		// **Select's own manipulation, and it needs no handles.** Every other
		// tool asks somebody to hit a line a few pixels wide; this one is the
		// whole part, which is how a person expects to move something in a
		// picture of a room. It is also why Select is not simply "no tool".
		//
		// @since v0.13
		struct SurfaceGrab {
			// Whether one is under way.
			bool Active = false;

			// Which panel it started in, so turning to another mid-drag does
			// not retarget it.
			size_t Viewport = 0;
			// Stable identifier for world.
			WorldId World;
			// Store incarnation that owns the captured entities.
			uint64_t StoreIdentity = 0;
			// Selection at the start, including members without transforms.
			std::vector<Entity> Selection;

			// The part that was taken hold of. The rest of the selection is
			// carried by the same rigid transform this one gets, which is what
			// keeps a built thing built rather than piling it into one place.
			Entity Primary;

			// What was carried, and where each member was before any of it.
			//@{
			std::vector<Entity> Instances;
			std::vector<engine::core::CFrame> Before;
			//@}

			// Whether anything actually moved, so a drag that found no surface
			// records nothing.
			bool Moved = false;
		};

		// The surface drag in flight, if any.
		SurfaceGrab SurfaceDragging;

		// One left gesture owns either a click, a direct surface move, or a
		// marquee. Keeping its origin at press time prevents a later panel from
		// inferring a different gesture after the pointer has already moved.
		struct ViewportGesture {
			// Whether this state is currently active.
			bool Active = false;
			// Whether dragging.
			bool Dragging = false;
			// Viewport receiving the pointer when this gesture began.
			size_t Viewport = 0;
			// Stable identifier for world.
			WorldId World;
			// Selected start.
			glm::vec2 Start{0.0f};
			// Monotonic timestamp at which the pointer gesture began.
			double StartedAt = 0.0;
			// Whether add.
			bool Add = false;
		};
		// Active click, drag, or marquee state for the studio viewport surface.
		ViewportGesture SurfaceGesture;

		// Reused transient outline geometry. It is editor draw preparation, never
		// world state, and retains capacity across viewport frames.
		struct SelectionOutlineBatch {
			// Entry declaration.
			struct Entry {
				// Coordinate frame associated with this record.
				engine::core::CFrame Frame{};
				// Vector value for half extent.
				engine::core::Vector3 HalfExtent{};
				// Corners kept in their declared order.
				std::array<engine::core::Vector3, 8> Corners{};
			};
			// Entries kept in their declared order.
			std::vector<Entry> Entries;
		};
		// Reused line geometry for the current selection outlines.
		SelectionOutlineBatch OutlineBatch;

		// Whether a dragged part turns to sit flat on what it lands on.
		//
		// **Off keeps the rotation it was authored with**, which is what
		// somebody laying out a grid of identical props wants; on is what
		// somebody dressing a slope wants. Neither is right often enough to be
		// the only behaviour, which is why it is a button rather than a rule.
		//
		// @since v0.13
		bool DragAligns = false;

		// Whether the selection shows which way it is facing.
		//
		// A box says nothing about its orientation: two parts sitting
		// identically may be turned a quarter apart, and the outline cannot
		// tell them apart. This draws the look out of the front face and the
		// up as an arrow round it.
		//
		// @since v0.13
		bool ShowFacing = false;

		// Carries the selection across whatever is under the cursor.
		//
		// **Called every frame with the Select tool in hand**, and does nothing
		// until the pointer crosses imgui's drag threshold - which is the same
		// line `DrawViewport` uses to decide a press was a click, so a
		// selection and a move cannot both fire from one gesture.
		//
		// @param viewport Which panel.
		// @param panel    That panel's projection, already resolved.
		// @return Whether a drag is in progress.
		// @since v0.13
		bool DragOnSurface(size_t viewport, const PanelProjection &panel);

		// Runs the surface mask brush in one viewport: aims it, and paints while
		// the button is held.
		void BrushViewport(size_t viewport, const PanelProjection &panel);

		// Ends the stroke under way, if there is one: as one undo step, or put back
		// as it was.
		void EndMaskStroke(bool keep);

		// Adds the brush ring and the painted cells to what a viewport's
		// `adornments` pass draws. Costs a comparison when the brush and its panel
		// are put away. Call inside `Universe::Enter`.
		void ShowMaskPaint(
			size_t viewport,
			engine::ecs::Store &store,
			const engine::core::Vector3 &eye,
			std::vector<engine::render::AdornmentLine> &lines,
			std::shared_ptr<const std::vector<engine::render::AdornmentFace>> &faces
		);

		// The nearest drawable thing along a ray, met as it is drawn: a mesh by its
		// triangles, and by its oriented box where it has none or is a posed skin.
		//
		// **Built from what is drawable rather than from the physics
		// broadphase**, for the reason `PickInViewport` gives: an editor picks
		// what it can see, and a part with no collider is still a part somebody
		// clicked on.
		//
		// @param world  Which scene.
		// @param ray    Where to look.
		// @param ignore Instances to leave out of the index entirely. **Left
		//        out rather than filtered from the hit**: a part that swallowed
		//        its own ray would rest on itself and never reach the floor.
		// @return The hit, or nothing.
		// @since v0.13
		std::optional<engine::core::RayHit> RaycastWorld(
			engine::world::WorldId world, const engine::core::Ray &ray, std::span<const Entity> ignore
		);

		// Draws the translate gizmo and runs a drag. Called from the overlay.
		//
		// @param viewport Which panel.
		// @param panel    That panel's mapping.
		// @return `true` when the pointer is over a handle, so the click that
		//         would otherwise pick is swallowed.
		bool DrawGizmo(size_t viewport, const PanelProjection &panel);
		// Draws the orientation control and the view buttons of one viewport, and acts on
		// their clicks.
		void DrawDirectionGizmo(size_t viewport, const PanelProjection &panel);
		// Draws the editor's world-space cursor in the selected viewport.
		void DrawCursor(size_t viewport, const PanelProjection &panel);

		// Outlines what every nearby part actually collides as.
		//
		// **The one thing a collider has that nothing else on screen shows.** A
		// part is drawn at its `scene::Bounds` and collides at its
		// `scene::Collider`, and those are the same number for a `MakePart` box
		// and nothing keeps them so. A mesh part whose hull was baked from the
		// wrong model, a rock still wearing the crate collider it was copied
		// from, a terrain tile whose triangles stop short of its edge - every
		// one of those reads as "the physics is wrong" and every one is obvious
		// in a second with an outline on it.
		//
		// A colour per face, stable across frames; see `ColliderView.cpp` for
		// why that is what makes a hull legible and why the colour is a hash
		// rather than a counter.
		//
		// @param viewport Which panel.
		// @param panel    Its projection, already resolved.
		// @since v0.17
		void DrawColliderOutlines(size_t viewport, const PanelProjection &panel);
		// The declared cells of the world a viewport shows, coloured by what the
		// world is doing with each. Drawn while `ShowStreamingCells` is on.
		void DrawStreamingCells(size_t viewport, const PanelProjection &panel);

		// Points a view at the adornments of the world it shows, plus the lines
		// this viewport's diagnostics add: the locked camera and light influence.
		//
		// Adornments are resolved per viewport, because rows are reused only
		// while the same world is built every frame. The preview slot and a
		// world hosted elsewhere get none.
		//
		// @param viewport Which panel.
		// @param world    The local world the view draws.
		// @param view     Built up to its camera and target.
		// @since v0.27
		void ResolveAdornments(size_t viewport, WorldId world, engine::render::View &view);

		// Where the selection is, as a gizmo needs it.
		//
		// @param world  The scene.
		// @param centre Filled in with the average position.
		// @return `false` when nothing selected has a place in the world.
		bool SelectionCentre(WorldId world, engine::core::Vector3 &centre);

		// How frames are paced, as the Preferences page sets them.
		//
		// **Live rather than start-up-only, unlike `Options::Uncapped`.** The
		// flag is what a launcher passes; these are what somebody changes while
		// looking at the frame graph, which is the only time the question comes
		// up. `Options::Uncapped` bypasses the persisted choice for one run and is
		// never written back.
		//
		// Off by default to keep the display's refresh out of the input path.
		// The Preferences page can enable it when display pacing is preferred.
		bool VerticalSync = false;

		// "Decoupled Display" on the Compute page. The loop never sleeps in
		// the driver: when a frame is due at the monitor's rate it polls the
		// swapchain (`Renderer::PollForFrame`), presents if an image is free,
		// and otherwise carries on with input and simulation and polls again,
		// so ticks are never held behind the display. The four rates below
		// still lower its frame rate. Off by default.
		bool DecoupledDisplay = false;
		// Frames a second a decoupled loop presents; 0 follows the monitor.
		float DisplayRateHz = 60.0f;
		// Single-frame buffer: with a mailbox swapchain the loop renders every
		// iteration and the display shows the newest finished frame. Off, a
		// frame is drawn only when the display is free and the loop yields
		// until it finishes.
		bool LatestFrame = false;
		// The last poll found no free image, so the next wait is a short one.
		bool DisplayPollMissed = false;
		// The monitor's refresh rate, or 60 when SDL cannot say.
		float DisplayRefreshHz() const;

		// Loop and present rates for the Decoupled Display readout. `Run`
		// counts loops and presents, and `SampleLoopRates` turns the counts
		// into per-second rates twice a second. The simulation rate beside
		// them is the focused world's, from `StatusBar.Simulation`.
		struct LoopRates {
			uint64_t Loops = 0;
			uint64_t Presents = 0;
			double WindowStart = 0.0;
			float LoopHz = 0.0f;
			float PresentHz = 0.0f;
		};
		LoopRates Rates;
		void SampleLoopRates();

		// Bypass the four adaptive presentation ceilings, leaving the simulation
		// tick alone. Off by default, so an idle editor sleeps.
		bool Uncapped = false;

		// The image deadline, independent of the update loop. A busy swapchain
		// does not consume its opportunity, and a late image does not cause a
		// burst of obsolete presents.
		engine::render::PresentationSchedule Presentations;

		// The four rates the ceiling is actually made of, in hertz.
		//
		// **One number could not answer this, and the symptom was a laptop.**
		// A single ceiling made an editor sitting behind a browser draw a hundred
		// and twenty identical pictures a second. What a person actually wants is
		// four different answers to two different questions - how often the
		// panels are rebuilt, and how often the world behind them is - and each
		// of those has a busy case and a quiet one.
		//
		// **They combine as a minimum rather than independently, and that is a
		// limit of the frame rather than of the preference.**
		// `render::Renderer::Render` owns the swapchain, the interface and the
		// present in one call, so a frame that redraws the panels also redraws
		// the world; there is no arrangement today where the two run at
		// different rates. The four knobs therefore set a ceiling each and the
		// lowest one that applies is what image acquisition is scheduled at.
		// Splitting them
		// for real means `Render` taking the world and the chrome separately,
		// which is a change to the shared renderer.
		//
		// 361 on any of them means "no ceiling from this one".
		//@{
		float InterfaceActiveHz = 120.0f;
		float InterfaceIdleHz = 20.0f;
		float RendererFocusedHz = 120.0f;
		float RendererUnfocusedHz = 10.0f;
		//@}

		// `Clock::Seconds()` when the editor last saw a key or the mouse.
		//
		// **Any SDL input event, not imgui's idea of one.** imgui reports
		// whether *it* wanted an event, which is false while somebody is flying
		// the viewport - and a camera being flown is the last moment to drop to
		// the idle rate.
		double LastInputSeconds = 0.0;

		// How long without input counts as idle, in seconds.
		//
		// Three, which is longer than a pause between keystrokes and shorter
		// than a glance away. Below about two the rate flickers while somebody
		// is reading their own scene.
		static constexpr double IDLE_AFTER_SECONDS = 3.0;

		// The ceiling that applies right now, from the four above and the
		// window's focus. Zero means no scheduled presentation.
		float PacingCeiling() const;

		// The rate `Run` schedules images at right now: `PacingCeiling` combined
		// with vertical sync, Decoupled Display and its display rate. Zero means
		// every update.
		float ScheduledRate() const;

		// The script editor's find bar: whether it is up, and what is in it.
		//
		// **One bar for every tab rather than one per tab.** Somebody hunting a
		// name is hunting it across the scripts they have open, and a find box
		// that emptied itself every time they switched tab would be a find box
		// they retype.
		//@{
		bool ShowFind = false;
		std::string FindText;
		std::string ReplaceText;
		bool FocusFind = false;
		bool FindMatchCase = false;
		//@}

		// The script editor's go-to-line field, opened with Ctrl+G.
		//@{
		bool ShowGoToLine = false;
		bool FocusGoToLine = false;
		std::string GoToLineText;
		//@}
		//@{
		std::string ComponentFilter;
		std::string CollectionTagDraft;
		engine::core::Name CollectionTagOriginal;
		bool CollectionTagEditing = false;
		bool CollectionTagFocus = false;
		uint64_t CollectionTagContext = 0;
		//@}

		// What the output panel is showing, and what it is searching for.
		//
		// **Three flags rather than a minimum level**, because "just the
		// warnings" is a question a threshold cannot answer. See `DrawOutput`.
		//@{
		bool ShowInfo = true;
		bool ShowWarnings = true;
		bool ShowErrors = true;
		std::string OutputFilter;
		//@}

		// How far a pick ray reaches, in metres.
		//
		// Bounded rather than infinite because `spatial::Raycast` takes a
		// distance and an unbounded one would walk every cell in the grid to
		// find nothing.
		static constexpr float PICK_REACH = 5000.0f;

		// Whether the ground grid and the origin axes are drawn.
		//
		// **On by default, and it is not decoration.** An empty world with no
		// grid is a black rectangle: no scale, no horizon, and no way to tell
		// where the origin is or which way is up.
		bool ShowGrid = true;

		// Appearance of the depth-tested and drag-overlay copies of the grid.
		// Plugins edit this one value and both paths read it each frame.
		engine::render::GroundGrid GridSettings;
		// Direction widget, cursor, orbit mode, direction lock, and config drafts.
		//@{
		bool ShowDirectionGizmo = true;
		bool ShowCursor = true;
		bool OrbitCamera = false;
		bool DirectionLocked = false;
		std::unordered_map<std::string, std::string> ComponentConfigDrafts;
		WorldId ComponentDraftWorld;
		uint64_t ComponentDraftEntity = 0;
		uint64_t ComponentDraftSelectionRevision = 0;
		uint64_t ComponentDraftStoreIdentity = 0;
		uint32_t ComponentDraftEpoch = 0;
		uint32_t ComponentDraftFrame = 0;
		uint64_t PropertyWidgetContext = 0;
		uint64_t PropertyWidgetSelectionRevision = 0;
		uint64_t PropertyWidgetStoreIdentity = 0;
		uint32_t PropertyWidgetEpoch = 0;
		uint32_t PropertyWidgetFrame = 0;
		bool PropertyWidgetContextValid = false;
		// Last value written for one subject and property in a drag gesture.
		// Defined in `src/EditorState.hpp`.
		struct PropertyGestureValue;
		std::vector<PropertyGestureValue> PropertyGestureValues;
		uint64_t PropertyGestureWaypoint = 0;
		uint64_t PropertyGestureRevision = 0;
		uint64_t PropertyGestureStore = 0;
		uint64_t PropertyGestureContext = 0;
		uint32_t PropertyGestureWidget = 0;
		CommandLog *PropertyGestureLog = nullptr;
		//@}

		// Whether particle emitters are drawn in Studio viewports. Kept separate
		// from each emitter's Enabled property so hiding effects is an editor view
		// decision and cannot modify the game being authored.
		bool ShowParticleEmitters = true;

		// Whether the Explorer lists `studio::HIDDEN_SERVICES`. View > View
		// Hidden Services.
		bool ShowHiddenServices = false;

		// Whether every nearby part's collider is outlined.
		//
		// **Off by default, which the grid is not**, and the difference is what
		// each is for: the grid is how you tell where the origin is in an empty
		// world, and this is how you answer a question about a scene that is
		// already built. It draws a segment per collider face over everything in
		// reach, so it is a thing to turn on while looking rather than a thing
		// to leave on while building.
		//
		// @since v0.17
		bool ShowColliders = false;

		// Whether every `LightProbeVolume` and `ReflectionProbe` shows its box and what its probes hold.
		// Without it only a selected one does.
		bool ShowProbes = false;

		// The viewport physics overlay, each part off by default: contact points
		// and normals, joints with their axes and limits, centres of mass, bodies
		// awake or asleep by sleeping set, wheels on the ground, and the limbs and
		// limits of ragdolls, radii of gyration, assembly roots, swept bodies,
		// triggers, network owners, and contact impulses with their materials.
		// See `PhysicsOverlay.cpp`.
		//@{
		bool ShowPhysicsContacts = false;
		bool ShowPhysicsJoints = false;
		bool ShowPhysicsMass = false;
		bool ShowPhysicsSleep = false;
		bool ShowPhysicsVehicles = false;
		bool ShowPhysicsRagdolls = false;
		bool ShowPhysicsInertia = false;
		bool ShowPhysicsAssemblies = false;
		bool ShowPhysicsContinuous = false;
		bool ShowPhysicsTriggers = false;
		bool ShowPhysicsOwners = false;
		bool ShowPhysicsImpulses = false;
		//@}

		// Draws the physics overlay into one viewport.
		void DrawPhysicsOverlay(size_t viewport, const PanelProjection &panel);

		// Draws the handles of the one selected constraint (limits, target,
		// speed, break loads, and its first attachment's turn rings, which aim
		// its axis) or attachment (move arrows and turn rings) while joints are
		// shown, and drags them. Whether the pointer is on one or dragging it.
		bool DrawPhysicsHandles(size_t viewport, const PanelProjection &panel);

		// The physics handle being dragged: the instance it edits, whether that
		// is an attachment, which handle, where it was drawn and which way it
		// moved when the drag began, its value then, the pointer then, and the
		// component's bytes then for undo. It belongs to the viewport it began
		// in, so another panel neither moves nor ends it.
		struct PhysicsHandleDrag {
			size_t Viewport = 0;
			WorldId World;
			Entity Target;
			bool Point = false;
			int Handle = -1;
			engine::core::Vector3 Position;
			engine::core::Vector3 Direction;
			float From = 0.0f;
			float Mouse[2] = {};
			// An attachment's frame in its part's space when the drag began.
			engine::core::CFrame Start;
			std::vector<std::byte> Before;
		};
		PhysicsHandleDrag HandleDrag;

		// Ends the drag in progress, if any, recording what it changed as one
		// undo step.
		void FinishHandleDrag();

		// Joins the two selected parts with a new instance of `klass`, as one
		// undo step, and selects the joint. See `ConnectParts`.
		void ConnectSelection(engine::ecs::ClassId klass);

		// The Insert menu's Constraint submenu.
		void DrawConnectMenu();

		// Whether the viewport labels visible mesh instances with their selected
		// level of detail.
		bool ShowActiveLod = false;

		// Whether impostors are coloured, and whether everything that has one is
		// drawn as it. See `render::Renderer::SetImpostorView`.
		//@{
		bool TintImpostors = false;
		bool ForceImpostors = false;
		//@}

		// Whether the viewport labels each character with its simulation tier,
		// reason and step interval. A replica's labels come from its authority's
		// rows; see `mono.studio/src/SimulationInspection.hpp`.
		bool ShowCharacterTiers = false;

		// Whether the viewport shows the ground rings for the configured LOD
		// distances.
		bool ShowLodDebugRadii = false;

		// Which shape the collider view draws.
		//
		// **Because a part has three of them and only one is in force.** A
		// `MeshPart` carries a bound, and its `CollisionGeometry` resolves to
		// both a convex hull and a triangle soup - `scene::BakeCollisionShapes`
		// bakes the pair - while `Collider::Shape` picks which the solver uses.
		// The question "why does this collide like that" is usually answered by
		// seeing the *other* two: a rock whose hull swallows the gap it should
		// have, a chunk whose bound is a box the size of the whole tile.
		//
		// @since v0.19
		enum class ColliderShapeView : uint8_t {
			// Whatever `Collider::Shape` selects, which is what actually
			// collides. The default, because it is the honest picture.
			Chosen,

			// The triangle soup, for anything that has one baked.
			Precise,

			// The convex hull, for anything that has one baked.
			Hull,

			// The part's own bound - the box a shape falls back to when its
			// name does not resolve.
			Bounds,
		};

		// Which of the three the collider view is drawing.
		//
		// Per editor rather than per part, because the question is asked of a
		// scene: flipping between `Chosen` and the other two while looking is
		// what makes the comparison, and doing it per part would mean answering
		// it before knowing which part is wrong.
		ColliderShapeView ColliderShapes = ColliderShapeView::Chosen;

		// Whether the collider view fills its faces as well as outlining them.
		//
		// **Filled is how a shape reads as a solid** and outlined is how two
		// overlapping ones stay separable, so this is a switch rather than a
		// decision. The fill is translucent and unsorted - an overlay has no
		// depth buffer - which is legible for one shape and a soup for a
		// hundred, and is the reason it is not simply always on.
		//
		// @since v0.19
		bool ColliderFill = true;

		// Whether the world is drawn without its textures while the collider
		// view is open.
		//
		// A wireframe over a photograph is not readable, which is the whole of
		// it. See `render::Renderer::SetUntextured`.
		//
		// @since v0.19
		bool ColliderHideTextures = true;

		// Light path probe geometry drawn for viewport diagnostics.
		engine::render::LightPathGeometry &LightPathProbes;
		// Lights collected for diagnostic overlays.
		std::vector<engine::render::SceneLight> DiagnosticLights;

		// Which viewport a panel index refers to, or null for the main one.
		//
		// **Also null for `PreviewSlot()`**, which is past the last extra and is
		// deliberately not a panel - `PresentWorld` rotates it in beside them
		// and relies on this returning null to tell them apart.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		// @return The state, or null when the index is the main viewport or is
		//         not a viewport at all.
		ViewportState *ExtraAt(size_t index) {
			return index == 0 || index > Extras.size() ? nullptr : &Extras[index - 1];
		}

		// The imgui title of a panel index. See `ViewportState::Title`.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		// @return A string valid until the panels are resized, or "Viewport 1" for
		//         an index that is not a panel.
		const char *ViewportTitle(size_t index) const {
			return index == 0 || index > Extras.size() ? "Viewport 1" : Extras[index - 1].Title.c_str();
		}

		// Whether a panel index is a viewport that is open.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		bool ViewportOpen(size_t index) const {
			if (index == 0) return ShowViewport;
			return index <= Extras.size() && Extras[index - 1].Open;
		}

		// What a panel's tab reads, which is not its identity: the scene it shows,
		// and "(FOCUSED)" on the panel the inspectors follow when several are open.
		//
		// **The scene it is showing.** With four
		// viewports open the tabs said "Viewport 1", "Viewport 2", "Viewport 3",
		// "Viewport 4" and nothing said which scene any of them held - so the
		// only way to find the one you wanted was to click each in turn.
		//
		// **imgui's `###` is what makes this legal.** A window's identity is its
		// title, which is why `ViewportState::Title` is minted once and never
		// changed; everything before `###` is drawn and everything from it is
		// hashed, so the text can change every frame while the window, its dock
		// node and the saved layout stay the same panel.
		//
		// `ViewportTitle` remains the identity and is what `SetWindowFocus` and
		// `FindWindowByName` must be given - `ImHashStr` restarts at `###`, so a
		// lookup by the bare identity would hash to something else. Use
		// `ViewportIdentity` for those.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		// @return A string to hand `ImGui::Begin`. Rebuilt per call.
		std::string ViewportLabel(size_t index) {
			const char *identity = ViewportTitle(index);
			const engine::world::WorldId world = ViewportWorld(index);

			std::string shown;
			if (Universe != nullptr && world.IsValid()) {
				const engine::core::Name name = Universe->NameOf(world);
				if (name.IsValid()) {
					shown = std::string(name.Text());
				}
			}
			if (shown.empty()) {
				// A panel with no world says what it is rather than nothing at
				// all, which is what an empty tab would read as.
				shown = identity;
			}

			// **Which panel the Explorer, Properties and Components follow**, once
			// there is more than one to choose from. They edit the world of
			// `FocusedViewport`, which outlives a click into another panel, so
			// imgui's own tab highlight is not the same fact.
			if (index == FocusedViewport) {
				size_t open = 0;
				for (size_t panel = 0; panel <= Extras.size(); panel++) {
					if (ViewportOpen(panel)) open++;
				}
				if (open > 1) shown += " (FOCUSED)";
			}
			return shown + "###" + identity;
		}

		// The string to give `SetWindowFocus` or `FindWindowByName` for a panel.
		//
		// **Not `ViewportTitle`.** `ImHashStr` restarts its hash at `###`, so
		// the id of a window opened as `Scene###Viewport 2` is the hash of
		// `###Viewport 2` and not of `Viewport 2`. Any prefix hashes the same,
		// so this is the shortest one that does.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		// @return A string valid until the next call for the same index.
		const char *ViewportIdentity(size_t index) {
			ViewportIdentityScratch = std::string("###") + ViewportTitle(index);
			return ViewportIdentityScratch.c_str();
		}

		// Starts Play with the character spawned where the focused viewport is
		// looking.
		//
		// **A forced spawn pad rather than a teleport after the fact.** A
		// character is built by `LoadCharacter` from whatever `FindSpawn`
		// answers; moving it afterwards is a visible frame in the wrong place
		// plus a race with the client that is joining. This puts the answer
		// where `FindSpawn` will read it and then starts the run normally.
		//
		// The pad is one instance named `PlayHere`, reused rather than made
		// afresh, so pressing this twenty times leaves one pad and not twenty -
		// and it is `NotArchivable`, so it is a thing the editor put in the
		// world rather than a thing the scene now contains.
		//
		// @param world The scene to start.
		void PlayFromCamera(engine::world::WorldId world);

		// Makes the editor hold `extras` panels beyond the main one.
		//
		// **One call for five containers, because they are one thing indexed
		// five ways.** A camera, an overlay slot, a compiled GUI list and its
		// router all belong to a panel; growing `Extras` without the others is a
		// subscript past the end of four vectors on the next frame.
		//
		// Only ever grows in practice - closing a panel clears its `Open` flag
		// rather than removing it, so the index a docked window was saved under
		// keeps meaning the same panel.
		//
		// @param extras How many panels beyond the main one.
		void ResizeViewports(size_t extras);

		// Opens another viewport panel, reusing a closed one if there is one.
		//
		// **Reuse first, because the alternative grows without bound.** A panel
		// closed from its title bar is still in `Extras`; handing it back is
		// what stops "New Viewport" from minting a fresh index every time
		// somebody opens and shuts one.
		//
		// The new panel starts where the main camera is, for the reason
		// `Initialise` gives: a panel opening at the identity looks past
		// whatever the world holds and reads as a panel that does not work.
		//
		// @return The panel's index, for a caller that wants to pin a world to
		//         it.
		size_t AddViewport();

		// Which panel's `+` was pressed this frame, plus one, or zero.
		//
		// **Recorded while drawing and acted on after**, because the button is
		// inside an amended dock tab bar and inside that panel's own `Begin`:
		// opening a viewport from in there would nest a window inside a window.
		size_t PendingViewport = 0;

		// The dock node the new panel should join.
		unsigned PendingViewportDock = 0;

		// The dock nodes that already grew a `+` this frame, so panels sharing
		// one do not each add their own. Cleared before the viewports draw.
		std::vector<unsigned> TabbedNodes;

		// Reopens a closed extra panel, or mints one. Never the main viewport.
		size_t AddExtraViewport();

		// The same, showing whatever a panel already open is showing.
		//
		// **What the `+` on a viewport's tab strip does.** It sits on one
		// panel's tabs, so it means "another view of this" - the world, the eye
		// and the angles are taken from the panel it was pressed on, and the new
		// panel is docked into the same node so it lands as a sibling tab rather
		// than floating over the scene.
		//
		// @param index The panel it was opened from.
		// @return The new panel's index.
		size_t AddViewportBeside(size_t index);

		// Which viewport the toolbar is reporting on.
		//
		// **The one you last clicked in, so the transport is about the picture
		// you are looking at.** With one viewport this is always zero and
		// nothing about the toolbar changes. With two it is the difference
		// between a scene selector that says what you are editing and one that
		// says what some other panel happens to be pinned to - and with two
		// worlds ticking in parallel, a readout naming the wrong one is worse
		// than no readout.
		//
		// Not saved: it follows a left click in a panel, its tab or its title
		// bar, and re-establishes itself on the first such click of a session.
		// A right or middle drag steers the panel under the pointer without
		// moving it, except in a client's view. See `SteeredViewport`.
		size_t FocusedViewport = 0;

		// Whether the keyboard is actually in that viewport right now.
		//
		// **Not the same question as `FocusedViewport`, and conflating them
		// flies the camera while somebody types in a property field.** That one
		// keeps naming the last viewport when focus moves to the explorer or the
		// properties panel - deliberately, so the transport readout does not
		// blank every time you click something. This one goes false, because the
		// camera must not answer to a keyboard that is somewhere else.
		//
		// Both are resolved together in `ResolveFocusedViewport`, from the same
		// window, which is what stops them disagreeing.
		bool FocusedIsViewport = false;

		// Frame in which a focused world or plugin TextBox owns keyboard input.
		int GuiTextInputFrame = -1;

		// The panel whose camera a right or middle drag is steering this frame,
		// or `NO_VIEWPORT`.
		//
		// **Steering a camera is not choosing what to edit.** A right-drag to
		// look or a middle-drag to pan works in whichever panel is under the
		// pointer, and the Explorer, Properties and Components stay on
		// `FocusedViewport`, so looking around a second panel does not retarget
		// them or clear the selection. `DriveCamera` drives this panel while the
		// drag lasts. Reset in `DrawInterface` before any panel draws and set by
		// the panel whose surface holds the drag.
		size_t SteeredViewport = NO_VIEWPORT;

		// The world a viewport is showing.
		//
		// **An extra viewport with no pin follows the active world**, which is
		// what makes a freshly opened panel show something rather than nothing.
		// The main viewport is always the active world; it has no pin of its own
		// because "the world being edited" is what it means.
		//
		// @param index 0 is the main viewport, 1..`Extras.size()` the others.
		// @return The world it draws, which may be invalid if there is none.
		WorldId ViewportWorld(size_t index) {
			const ViewportState *extra = ExtraAt(index);
			if (extra != nullptr && extra->World.IsValid()) {
				return extra->World;
			}
			return Active;
		}

		// Whether the pointer is over a panel's surface, with nothing in front of it.
		bool PanelHovered(size_t viewport) {
			const ViewportState *extra = ExtraAt(viewport);
			return extra != nullptr ? extra->Hovered : ViewportHovered;
		}

		// Whether the pointer is over the panel's direction gizmo or a button under it,
		// where a click is not one on the world.
		bool OverViewControls(size_t viewport);

		// Whether the left button went down on one of those and is still held. Tools, the
		// game and its interface take no press meanwhile.
		bool ViewControlHeld = false;

		// Where the rotation is up to, over the *open* panels rather than over
		// all of them.
		size_t RoundRobin = 0;

		// The slot whose frame-scoped graph resources were last composed. The
		// graph shares those resources between Studio's sequential render calls,
		// so a different slot must rebuild its scene and interface layers before
		// it may reuse the composite.
		std::optional<size_t> LastGraphViewport;
		// Generation of the last composed frame-graph render.
		uint64_t LastGraphRenderGeneration = 0;

		// A requested scene capture has to receive a frame from its named panel,
		// even when the last frames of a bounded headless run fall on previews.
		std::optional<size_t> PendingSceneCaptureViewport;

		// F2 screenshot state. `ScreenshotViewport` is the panel asked for; its
		// next render goes to a 1920x1080 target with a copy of its camera and
		// `ScreenshotToken` holds the pending capture. The toast is drawn over
		// `ScreenshotToastViewport` until `ScreenshotToastUntil` (imgui time) as
		// panel chrome, so the scene capture never contains it.
		std::optional<size_t> ScreenshotViewport;
		uint64_t ScreenshotToken = 0;
		// The panel that will show the screenshot's image, and whether it does yet.
		// A shown image is a few frames older than the render that asked for it.
		// The panel's interface is laid out by `ScreenshotPriorImage`, the pixel
		// size shown before it, until its own shape is back.
		std::optional<size_t> ScreenshotImageViewport;
		glm::uvec2 ScreenshotPriorImage{0u};
		bool ScreenshotImageShown = false;
		size_t ScreenshotToastViewport = 0;
		double ScreenshotToastUntil = -1.0;

		// Takes the pending screenshot once the renderer has it and starts the
		// PNG write. Called once a frame after the viewport render.
		void CollectScreenshot();

		// This frame's rotation, rebuilt at the top of `PresentWorld`.
		//
		// A member rather than a local so its storage survives the frame: the
		// list is the open panels plus `PreviewSlot()`, and rebuilding it every
		// frame in a fresh vector would allocate on every frame to say the same
		// thing it said on the last one.
		std::vector<size_t> Candidates;

		// The most recent submitted result for each viewport slot. The texture is
		// retained per slot, so its counters have to be retained beside it or a
		// round-robin frame from another panel labels the visible image.
		std::vector<engine::render::FrameResult> ViewportResults;

		// --- dialogs -----------------------------------------------------------
		//
		// Modal state, held here rather than in statics inside the drawing
		// functions. A static would be shared between two editors in one
		// process, which is a thing a test does.

		//@{
		bool AskingSaveAs = false;
		bool AskingOpen = false;
		bool AskingUniverseLoadPermissions = false;
		//@}
		// Interactive replacement awaiting confirmation of unsaved changes.
		DestructiveAction PendingDestructiveAction = DestructiveAction::None;
		// Open target retained while confirmation is pending.
		std::filesystem::path PendingDestructivePath;
		// Quit requested while another modal may still need attention.
		bool QuitRequested = false;

		// Whether the Rojo sync dock is open. See `DrawRojoSync`.
		bool ShowRojoSync = false;

		// The two sync documents are independent inputs, so changing one does not
		// replace the path somebody is preparing for the other.
		//@{
		char RojoProjectPath[4096] = {};
		char RojoUniversePath[4096] = {};
		// The Rojo panel's "Roblox" option and the place it imports first.
		bool RojoThroughRoblox = false;
		char RojoBasePlace[4096] = {};
		//@}
		// Which of the file modals is up. At most one at a time.
		//@{
		bool AskingExport = false;
		bool AskingExportDestination = false;
		bool AskingExportPreflight = false;
		bool AskingImport = false;
		bool AskingImportUniverse = false;
		bool AskingNewWorld = false;
		// The current new world creation error, if any.
		std::string NewWorldError;
		//@}
		// What the modal's two text fields hold.
		//
		// **Shared across the dialogs rather than one pair each**, because only
		// one is ever open - and a field per dialog is a field somebody forgets
		// to clear, so the New World box opens holding the last export path.
		//@{
		std::string PathBuffer;
		std::string NameBuffer;
		//@}

		// Incremental content copy for the active unified export.
		AssetGrounding ExportAssetGrounding;

		// Unified export dialog, frozen preflight, and active staging lifetime.
		//@{
		ExportOptions ExportChoices;
		std::optional<ExportRequest> PreparedExportRequest;
		ExportPreflight PreparedExportPreflight;
		std::optional<ExportRequest> ActiveExportRequest;
		std::filesystem::path ExportStagingRoot;
		ExportPhase ActiveExportPhase = ExportPhase::Idle;
		//@}

		// One world import prepared away from the UI thread. Its task,
		// `EditorState::WorldImport`, touches only these bytes and atomics until
		// it has ended; `PumpWorldImport` owns the universe.
		//@{
		engine::game::PreparedWorldImport &PreparedWorld;
		std::string WorldImportError;
		std::atomic<engine::game::WorldImportPhase> ActiveWorldImportPhase{
			engine::game::WorldImportPhase::Read
		};
		std::atomic<float> WorldImportFraction{0.0f};
		bool WorldImportCommitPending = false;
		// The `--camera` pose, held for the world `--demo` imports so that world
		// opens there too instead of at the default pose a new world gets.
		std::optional<ViewportCameraPose> DemoCameraPose;
		// The `--run` mode, held for the same world: it is still being read when
		// the worlds that are there at startup begin.
		RunMode DemoRunMode = RunMode::Edit;
		engine::core::Name WorldImportDestination;
		bool WorldImportActive = false;
		//@}

		// Read-only manifest metadata shown before a multi-file universe is
		// allowed to add content sources to this editor.
		//@{
		std::filesystem::path PendingUniverseOpenPath;
		engine::game::GameInfo &PendingUniverseOpenInfo;
		bool AllowUniverseHttp = false;
		size_t UniverseLoadScope = 0;
		// A Save As target that already exists, waiting for the Replace
		// confirmation. Empty when nothing is waiting.
		std::filesystem::path ConfirmOverwritePath;
		// The New, Open or Exit that chose Save in the unsaved-changes prompt
		// and is waiting for Save As to finish. Dropped if Save As is closed.
		DestructiveAction AfterSaveAction = DestructiveAction::None;
		std::filesystem::path AfterSavePath;
		//@}

		// What the explorer's, the properties panel's and the keybind page's
		// filter boxes hold.
		//@{
		std::string ExplorerFilter;
		std::string PropertyFilter;
		std::string KeybindFilter;
		//@}

		// The id of the keybind row waiting for keys, or empty for none, and
		// the keys gathered for it so far.
		std::string RebindingId;
		KeyCapture RebindingCapture;
		// Frame on which the capture row was activated.
		int RebindingStartFrame = -1;

		// --- queued actions -------------------------------------------------
		//
		// See `ApplyPendingActions`. Every one of these is something a panel
		// asked for while it was inside `Universe::Enter` and could not do
		// there.

		// An insert the explorer asked for, applied outside `Universe::Enter`.
		struct PendingInsertAction {
			// Where it goes, what it is, and what it hangs off.
			//@{
			WorldId World;
			engine::ecs::ClassId Class;
			Entity Parent;
			//@}
		};

		// A rename the tree asked for, applied outside `Universe::Enter`.
		struct PendingRenameInstanceAction {
			// Which instance, and what to call it.
			//@{
			WorldId World;
			Entity Instance;
			std::string To;
			//@}
		};

		// A move within one world, applied outside `Universe::Enter`.
		struct PendingReparentAction {
			// Which world it happens in.
			WorldId World;

			// Everything to move, which is one row for a menu action and the
			// whole selection for a drag that started on a selected row.
			//
			// **A list rather than a single handle**, because dragging a
			// multi-selection and having one part of it move is worse than
			// either outcome: the author sees the gesture work and finds out
			// later that most of it did not.
			std::vector<Entity> Instances;

			// What to parent them to, or null for a root.
			Entity Parent;

			// Store that produced the dragged handles, or zero for a direct command.
			uint64_t StoreIdentity = 0;
		};

		// A reparent whose two ends are in different worlds.
		//
		// **A separate action from `PendingReparentAction`, because it is a
		// separate operation.** Within a world a move is a `SetParent` and the
		// instance keeps its handle. Across two it cannot: an `ecs::Entity` is
		// an index into one store, so the subtree is described, rebuilt on the
		// far side and the original destroyed. The handle changes, which means
		// selection, open script tabs and anything else holding one have to be
		// told - and a single struct covering both would make that
		// "sometimes".
		struct PendingMoveAction {
			// Where it comes from and where it goes.
			//@{
			WorldId Source;
			WorldId Target;
			Entity Instance;
			//@}
			// What to parent it to in `Target`, or null for a root there.
			Entity Parent;

			// Source store incarnation captured by the drag gesture.
			uint64_t SourceIdentity = 0;
			// Destination store incarnation captured when the drop is accepted.
			uint64_t TargetIdentity = 0;
			// Every root of a multi-selection drag, `Instance` among them; empty
			// when only `Instance` moves.
			std::vector<Entity> Instances;
		};

		// A script the explorer asked to open, applied outside `Universe::Enter`.
		struct PendingScriptAction {
			// Which script, and where it lives.
			//@{
			WorldId World;
			Entity Instance;
			//@}
		};

		// Whether the pointer is over the viewport panel, and whether a drag
		// that started there is still in flight. Two questions rather than one:
		// a look that leaves the rectangle is still that look, and a camera
		// that stopped at the edge would be unusable exactly when somebody is
		// turning quickly.
		bool ViewportHovered = false;

		// Whether a look-drag is in flight.
		bool ViewportActive = false;

		// Whether a middle-drag pan is in flight.
		//
		// Held for `ViewportActive`'s reason: a pan that stopped the moment the
		// pointer left the panel would be unusable exactly when somebody is
		// dragging the view a long way.
		bool ViewportPanning = false;

		// Which panels are open. Not saved here - imgui's ini remembers it, and
		// a second copy would be the drift rule 2 is about. These are the
		// current frame's answer, passed to `ImGui::Begin` and read back.
		//@{
		bool ShowViewport = true;
		bool ShowExplorer = true;
		bool ShowWorlds = true;
		bool ShowProperties = true;
		bool ShowUiAuthoring = false;
		std::string UiDocumentImportPath;
		std::string UiDocumentExportPath;
		std::string UiThemeTokenImportPath;
		std::string UiLocalizationImportPath;
		std::string UiDocumentStatus;
		// The name typed for a new theme token, style declaration or animation
		// marker. One panel section shows at a time, so they share it.
		std::string UiAuthoringNameDraft;
		std::unordered_map<std::string, std::string> UiAuthoringTextDrafts;
		// The selected world, store incarnation and entity form the draft identity.
		WorldId UiAuthoringDraftWorld;
		uint64_t UiAuthoringDraftEntity = 0;
		uint64_t UiAuthoringDraftStoreIdentity = 0;
		uint64_t UiAuthoringDraftSelectionRevision = 0;
		uint32_t UiAuthoringDraftEpoch = 0;
		bool ShowComponents = true;
		// Whether the Components panel draws components documented as hidden.
		bool ShowHiddenComponents = false;
		bool ShowScripts = false;
		// Window IDs the dock tab menu asked to close, consumed by BeginPanel
		// and DrawScripts. Script windows close one per frame.
		std::vector<uint32_t> PanelCloses;
		// Script document window IDs drawn this frame, for "Close All Scripts".
		std::vector<uint32_t> ScriptWindows;
		// The dock node and tab window the open tab menu was raised on.
		uint32_t DockMenuNode = 0;
		uint32_t DockMenuWindow = 0;
		bool ShowDatasets = false;
		bool ShowDataStores = false;
		bool ShowLocalization = false;
		bool ShowInputActions = false;
		bool ShowEffectTimeline = false;
		bool ShowWorldStreaming = false;
		bool ShowFoliage = false;
		bool ShowTerrain = false;
		bool ShowVirtualDevices = false;
		bool ShowStreamingCells = false;
		bool ShowVegetation = false;
		bool ShowStrandEditor = false;
		bool ShowBiomeEditor = false;
		bool ShowPlanet = false;
		bool ShowPhysicsSettings = false;
		bool ShowSurfaceMasks = false;
		bool ShowCdn = false;
		bool ShowOutput = true;
		int FocusOutput = 0;
		//@}

		// Closed by default: it is a panel somebody opens to change one thing.
		bool ShowSettings = false;
		// Set when Preferences is opened by a command, consumed by its next
		// `Begin`.
		bool FocusSettings = false;

		// The dataset editor's selected store, row, filter and typed JSON draft.
		//@{
		engine::world::BusKind DatasetStore = engine::world::BusKind::DataStore;
		std::string DatasetFilter;
		std::string DatasetSelectedKey;
		std::string DatasetKeyDraft;
		std::string DatasetValueDraft;
		std::string DatasetEditError;
		bool DatasetCreating = false;
		//@}

		// The live instances: the way back to a client's view and to the server's.
		//
		// **Starting or stopping a run opens no panel and brings none forward.** A
		// person who records a play has the tool they read in front of them, and it
		// shares a dock with this one. Only the client's own viewport may appear.
		bool ShowLiveInstances = true;

		// --- v0.10's panels ----------------------------------------------------
		//
		// All closed by default. Each of these answers a question somebody has
		// occasionally and none of them earns permanent space in the layout -
		// which is what the View menu and the palette are for.

		// The undo stack as a list. See `DrawHistory`.
		bool ShowHistory = false;

		// The local content store. See `DrawAssets`.
		bool ShowAssets = false;

		// Per-CDN-item CPU, GPU, and residency accounting. See `DrawAssetProfiler`.
		bool ShowAssetProfiler = false;
		// What content work cost over time. See `DrawContentProcessing`.
		bool ShowContentProcessing = false;

		// Last-tick solver topology and measured frame-graph stages. See
		// `DrawPhysicsSolver`.
		bool ShowPhysicsSolver = false;
		// Profiler Snapshot declaration.
		struct ProfilerSnapshot {
			// Whether paused.
			bool Paused = false;
			// Total wall-clock milliseconds represented by the captured profiler frame.
			float FrameMilliseconds = 0.0f;
			// Captured frame milliseconds outside any named profiler span.
			float UnmarkedMilliseconds = 0.0f;
			// Number of profiler spans discarded because the retained frame buffer
			// filled.
			size_t Dropped = 0;
			// Spans kept in their declared order.
			std::vector<DiagnosticSpan> Spans;
		};
		// Last completed frame's physics profiler snapshot for the diagnostics panel.
		ProfilerSnapshot PhysicsProfiler;
		// Content Asset Profile declaration.
		struct ContentAssetProfile {
			// Interned content name whose residency is summarized by this row.
			engine::core::Name Name;
			// Asset category used to group this residency record.
			engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;
			// Compressed content bytes fetched from the selected origin.
			uint64_t PulledBytes = 0;
			// Bytes occupied by decoded data before CPU or GPU residency accounting.
			uint64_t DecodedBytes = 0;
			// Bytes retained in CPU-side content caches.
			uint64_t CpuResidentBytes = 0;
			// Device bytes it was admitted with, shown until the renderer names it.
			uint64_t GpuResidentBytes = 0;
			// Number of updates.
			uint32_t Updates = 0;
			// Number of failures.
			uint32_t Failures = 0;
		};
		// Number of content asset profiles.
		std::unordered_map<uint32_t, ContentAssetProfile> ContentAssetProfiles;

		// Whether each node editor is open. Closed by default: they are for
		// somebody editing a pipeline, and every other session should not pay a
		// panel for it.
		//@{
		bool ShowRenderPipeline = false;

		// The frame as a grid rather than as a canvas: every pass across the
		// top, every resource down the side. See `Editor::DrawPipelineProfile`.
		bool ShowPipelineProfile = false;

		// Which resource the profile panel is showing a picture of.
		//
		// **The grid says who wrote what; this says what they wrote.** Unset is
		// the panel being a grid, which is what it was before and what it should
		// go back to when nobody is looking at anything in particular - a
		// readback costs a download every frame and should not run because
		// somebody left a window open.
		//
		// @since v0.11
		engine::core::Name ProfileWatched;
		//@}

		// The Render Pipeline canvas draws `EditorState::RenderPipelines`, an editor
		// over the universe's `PipelineSet`. It loads when the world or the selected
		// pipeline changes, never while a gesture is in progress.
		//@{
		std::unique_ptr<engine::angview::View> RenderPipelineCanvas;
		// Inspector field being edited, so one drag or typing run is one undo step.
		std::string RenderPipelineEditing;
		// Preview pictures by node id, and the painter handle each one is drawn
		// under. The canvas asks NodeImages for a handle and aspect at layout
		// time; the painter resolves the handle to the texture each frame.
		std::unordered_map<std::string, uint64_t> RenderPipelinePreviewHandles;
		std::unordered_map<uint64_t, void *> RenderPipelinePreviewTextures;
		// Width over height of each picture, so a resource keeps its shape.
		std::unordered_map<uint64_t, float> RenderPipelinePreviewAspects;
		std::unordered_map<uint32_t, size_t> RenderPipelineRenderedSlots;
		WorldId RenderPipelineWorld;
		// World index the panels last tried to load, successful or not.
		std::optional<uint32_t> RenderPipelineTriedWorld;
		engine::core::Name RenderPipelineInstalledName;
		char RenderPipelineFilter[64] = {};
		char RenderPipelineNewName[64] = {};
		float RenderPipelinePreviewFps = 5.0f;
		double RenderPipelinePreviewNext = 0.0;
		// Frame the canvas once it next knows its size.
		bool RenderPipelineFrameWanted = false;
		//@}

		// Where the add-file and add-folder dialogs are looking.
		//
		// **A `std::string` and no longer a fixed buffer**, because it is no
		// longer typed into: `FilePrompt` and `FolderPrompt` own the text field
		// and hand back what was browsed to.
		std::string AssetBrowsePath;

		// What the person typed into the store list's filter.
		std::string AssetFilter;

		// One entry per asset the worlds use. Rebuilt on demand.
		std::vector<GalleryEntry> Gallery;

		// The signing seed, for a publish.
		//
		// **Never saved, and the buffer is cleared with the editor.** A key kept
		// in the preferences file is a key that signs anything anybody drops in
		// the content folder - `cdn::PublishLocal` carries the argument.
		char AssetSigningKey[128] = {};

		// What the last import or publish said.
		std::string AssetStatus;

		// What the store has published, as of the last refresh.
		//
		// Held rather than re-read, for `RefreshPickerContents`' reason. Shared
		// by every picker and by the Assets panel, because they are looking at
		// one store and two copies would disagree the moment one refreshed.
		std::vector<engine::assets::PublishedEntry> PickerContents;

		// What is sitting in `raw/`, as of the last refresh.
		std::vector<engine::assets::RawEntry> PickerRaw;

		// Every place the assets panel can list, as of the last refresh.
		//
		// **Rebuilt with the store rather than per frame**, for the same reason:
		// a tab per directory source parses that source's manifest, and there is
		// no more reason to do that every frame than there is to stat `raw/`
		// every frame. Rebuilt when the panel opens, after an import or a
		// publish, and when the content sources are edited - which is exactly
		// when the answer can have changed.
		std::vector<CatalogueTab> AssetTabs;

		// Bumped whenever `AssetTabs` is replaced.
		//
		// What makes the cached row list below safe: it holds pointers into a
		// tab's entries, and a rebuilt catalogue moves them. Comparing the
		// number is how the cache learns that without having to be told by every
		// caller that rebuilds.
		uint64_t AssetTabsRevision = 1;

		// The catalogue rows the assets panel is drawing: filtered, then sorted.
		//
		// **Cached, because filtering and sorting the whole catalogue every
		// frame was half of `build interface`.** `ImGuiListClipper` already
		// bounds how many rows are *drawn*, but the list it clips has to exist
		// first - so a store of two thousand assets paid two thousand fuzzy
		// matches and a sort with string comparisons at the frame rate to
		// produce a list identical to the previous frame's. Sorting by the
		// address column made it worse still: the comparator builds a hex string
		// per comparison.
		//
		// Rebuilt when the tab, the filter, the sort order or the catalogue
		// changes - which is exactly when the answer can differ.
		//@{
		std::vector<const CatalogueEntry *> AssetRows;
		const void *AssetRowsTab = nullptr;
		std::string AssetRowsFilter;
		int AssetRowsKind = -1;
		int AssetKindFilter = -1;
		uint64_t AssetRowsRevision = 0;
		int AssetPage = 0;
		int AssetPageSize = 100;
		//@}

		// The tab bar's imgui ids, one per entry in `AssetTabs`.
		//
		// Built with the tabs rather than with the frame: they are a function of
		// the catalogue alone. See `AssetTabsRevision`.
		//@{
		std::vector<std::string> AssetTabLabels;
		uint64_t AssetTabLabelsRevision = 0;
		//@}

		// The local store's root, as text, for the line the assets panel draws.
		//
		// Fixed for the run, and `std::filesystem::path::string()` allocates.
		std::string AssetRootText;

		// What the person typed into a picker's filter.
		std::string PickerFilter;

		// Whether a `...` button was pressed this frame.
		//
		// **The open is deferred because of imgui's id stack.** A property's
		// widget is inside a `PushID`, so an `OpenPopup` there computes a
		// different id than the `BeginPopupModal` at the window's root - and the
		// modal would silently never appear.
		bool PickerWanted = false;

		// Which kind the open picker is listing.
		engine::assets::AssetKind PickerKind = engine::assets::AssetKind::Unknown;

		// Which property it was opened for, so the frame it is confirmed knows
		// what to write.
		//
		// **A name rather than a descriptor pointer.** A modal spans frames and
		// the class table is rebuilt by registration - rule 3, and the reason
		// every handle in this editor is a value.
		engine::core::Name PickerProperty;

		// World selected when the picker opens.
		WorldId PickerWorld;
		// Incarnation of that world's store.
		uint64_t PickerStoreIdentity = 0;
		// Instances selected when the picker opens.
		std::vector<Entity> PickerSelection;

		// The class that declared the chosen row. Two unrelated classes may use
		// the same property spelling, and confirming one picker must not write the
		// other meaning onto a mixed selection.
		engine::ecs::ClassId PickerOwner;

		// What that property's type is, carried across the frames the modal is
		// open.
		//
		// **Because `game::WriteProperty` refuses a value whose `Type` does not
		// match the descriptor's, and a default-constructed `PropertyValue` is
		// `Opaque`.** The confirm path used to build one from nothing and set
		// only `Name` on it, so every choice made in this picker - mesh,
		// texture, material, sound, image - was refused by the one line at the
		// top of `WriteProperty` and nothing anywhere said so. The property
		// stayed blank, the part kept the fallback cube, and typing the same
		// string into the field beside it worked, because that path starts from
		// the value it read and keeps its type.
		//
		// Carried rather than assumed to be `Name`: `ContentKindOfProperty` only
		// happens to match `Name` properties today, and an assumption that holds
		// by coincidence is how this broke in the first place.
		engine::ecs::PropertyType PickerType = engine::ecs::PropertyType::Opaque;

		// The engine's own assets, offered beside the store's.
		//
		// **Separate from `PickerContents` because it means something else.**
		// That one is the published manifest and its emptiness is a message
		// somebody acts on; these exist in every process whether or not
		// anything has ever been published, so folding them in would make
		// "nothing published" unsayable.
		//
		// Filled from `EngineAssets`, which is also what the assets panel's
		// engine tab draws - one enumeration, so the two cannot offer different
		// sets.
		std::vector<engine::assets::PublishedEntry> PickerBuiltins;

		// The name a picker is currently offering.
		std::string PickerChoice;

		// What is moving to and from the origins. See `DrawNetwork`.
		bool ShowNetwork = false;
		// Last completed frame's network profiler snapshot for the diagnostics panel.
		ProfilerSnapshot NetworkProfiler;

		// The control surface's own panel. See `DrawControl`.
		bool ShowControl = false;

		// Team create's panel. See `DrawTeamCreate`.
		bool ShowTeamCreate = false;

		// Team chat's panel. See `DrawTeamChat`.
		bool ShowTeamChat = false;

		// Which panel the per-panel colour rows are editing.
		//
		// **Not saved.** It is where somebody's cursor was in a settings page,
		// not a preference - and a restored one would open the page on a panel
		// they have no memory of choosing. Indexes `SkinnablePanels`.
		//
		// @since v0.13
		int ColourPanel = 0;

		// The command bar. See `DrawCommandBar`.
		//
		// @since v0.13
		bool ShowCommandBar = false;

		// What is typed into it.
		//
		// A character buffer for `InputText`'s sake, like the team-create
		// fields: this repository's imgui has no `imgui_stdlib` on its link
		// line.
		char CommandField[1024] = {};

		// The caret and focus reported by the field's callback.
		//@{
		int CommandCaret = 0;
		bool CommandFieldActive = false;
		//@}

		// The command completion popup. The replacement is requested here and
		// applied by `EditCommandField` on the next field callback, so imgui owns
		// every edit to its buffer.
		//@{
		bool CommandPopupOpen = false;
		int CommandPopupChoice = 0;
		int CommandPopupAnchor = 0;
		int CommandPopupCaret = -1;
		int CommandReplaceFrom = -1;
		bool CommandRefocus = false;
		std::string CommandInsert;
		std::vector<Completion> CommandCompletions;
		//@}

		// What has been run, oldest first, so the arrows can walk back through
		// it.
		//
		// **Kept even when a command failed.** A command with a typo in it is
		// exactly the one somebody wants back to fix rather than retype.
		std::vector<std::string> CommandHistory;

		// Where the arrows have walked to, or -1 for "at the prompt".
		int CommandCursor = -1;

		// The runtime commands are run in, and the scene it was built against.
		//
		// **Kept between commands, so globals persist.** A bar that threw its
		// VM away after every line would make `local helper = ...` on one line
		// and using it on the next impossible, which is most of what a person
		// wants a prompt for. Rebuilt when the active scene changes, because a
		// runtime is bound to one store.
		//
		// **Its own runtime rather than a plugin's**, so a command cannot spend
		// a plugin's step budget or see its globals - the same reason plugins
		// get one each.
		LoadedPlugin CommandHost;

		// Which scene `CommandHost` is bound to.
		//
		// A runtime belongs to one store, so this is what the rebuild above
		// compares against: when the active scene stops matching it, the VM is
		// made again for the new one.
		engine::world::WorldId CommandWorld;

		// This editor's presence among the others, and the edits between them.
		// Idle - and holding no socket - until somebody opens the panel and
		// asks it to look.
		//
		// Held by pointer because it borrows the command log and the universe,
		// and both are built during `Initialise` rather than at construction.
		std::unique_ptr<TeamCreate> Team;
		// Time when the latest team presence update was sent.
		double TeamPresenceAt = 0.0;

		// What the team-create fields hold while somebody is editing them.
		// Kept on the editor rather than static inside the draw, for
		// `ControlPortField`'s reason: a panel that is closed and reopened
		// should not forget what was half typed into it.
		//
		// Character buffers rather than strings, because that is the imgui this
		// repository vendors - there is no `imgui_stdlib` on the link line and
		// adding one for three fields would widen what the editor pulls in.
		//@{
		char TeamNameField[64] = {};
		char TeamKeyField[80] = {};
		char TeamPointField[64] = {};
		char TeamJoinField[64] = {};
		int TeamPortField = 0;
		int TeamPeerLimitField = 8;
		bool TeamPrivateField = false;
		bool TeamJoinPrivateField = false;
		bool TeamRevealKey = false;
		std::string TeamStatus;
		// Larger than `MAXIMUM_CHAT_BYTES`; sending cuts to that limit.
		char TeamChatField[512] = {};
		// How many chat lines the chat panel has shown, to count unread ones.
		uint64_t TeamChatSeen = 0;
		bool TeamChatRefocus = false;
		int TeamTestPortField = 0;
		// The team test state and generation last told to this editor's person.
		uint8_t TeamTestNoticedState = 0;
		uint32_t TeamTestNoticedGeneration = 0;
		//@}

		// The plugins panel. See `DrawPlugins`.
		bool ShowPlugins = false;

		// Editors over the two plugin-owned interface registries.
		//@{
		bool ShowToolbarEditor = false;
		bool ShowDockWidgetEditor = false;
		bool ShowRobloxImport = false;
		//@}

		// The `ToggleCommandShape` whose rows `RunToggleShortcuts` registered.
		std::optional<uint64_t> RegisteredToggleShape;

		// Sparse toolbar overrides and the draft for a user-created tab.
		//@{
		ToolbarPreferences ToolbarPrefs;
		bool ToolbarPreferencesLoaded = false;
		ToolbarLayoutView ToolbarLayout;
		bool ToolbarLayoutDirty = true;
		char ToolbarTabDraft[64] = {};
		char ToolbarRenameDraft[64] = {};
		std::string ToolbarRenamingTab;
		BuiltinStudioTool DrawingBuiltinTool = BuiltinStudioTool::None;
		//@}

		// Whether the selected tab's controls showed a horizontal scrollbar last
		// frame. `DrawToolbar` reserves its height so it never covers a row.
		bool ToolbarRowsScroll = false;

		// Event-driven Roblox analysis and asset mapping state. The place is
		// decoded only when a path is confirmed, never once per frame.
		//@{
		std::string RobloxImportPath;
		// Shared with the worker that builds it.
		std::shared_ptr<const engine::bake::RobloxModel> RobloxImportModel;
		RobloxImportAnalysis RobloxAnalysis;
		RobloxAssetMappings RobloxMappings;
		RobloxClassMappings RobloxClassMap;
		std::vector<RobloxAssetChoice> RobloxChoices;
		std::vector<RobloxRojoSubject> RobloxRojoScripts;
		std::string RobloxImportStatus;
		std::string RobloxMappingIdentifier;
		std::string RobloxMappingBrowsePath;
		std::string RobloxRojoBrowsePath;
		bool RobloxMappingsLoaded = false;
		bool RobloxImportApplied = false;
		bool RobloxImportDisableScripts = true;
		bool RobloxImportConvertTerrain = true;
		// A `rbxl download-assets` folder; when set, mesh parts and unions
		// import drawing their meshes. See `RobloxImportOptions::RobloxAssets`.
		char RobloxAssetsFolder[4096] = {};
		int RobloxSelectedScript = -1;
		char RobloxImportFilter[256] = {};
		//@}

		// Enabled overrides by stable plugin id. Missing means the manifest's
		// default. Kept outside the plugin folder so updates do not overwrite a
		// person's choice.
		std::map<std::string, bool, std::less<>> PluginEnabled;
		// Persistent-state status and the filesystem reload scan state.
		//@{
		bool PluginStateLoaded = false;
		PluginReloadTracker PluginReloader;
		// Reload waits for widget iteration and active world entries to finish.
		size_t PluginWidgetDrawDepth = 0;
		size_t PluginUseDepth = 0;
		bool PluginReloadPending = false;
		// A deferred Studio-only reload may keep playtest runtimes on retained
		// stores.
		bool PluginReloadPreservesPlaytest = false;
		bool PluginReloadInProgress = false;
		std::vector<PluginReloadRoot> PluginReloadRoots;
		double NextPluginRootScanSeconds = 0.0;
		//@}

		// Isolated procedural preview and editor-only input drafts.
		bool ShowProcedural = false;
		// Isolated editor for procedural preview edits.
		std::unique_ptr<ProceduralEditor> ProceduralPreview;
		// Draft values shown by the procedural panel.
		std::unique_ptr<ProceduralPanelState> ProceduralPanel;
		// World currently associated with the preview.
		WorldId ProceduralWorld{};
		// Renderer ownership key for preview content.
		engine::core::Name ProceduralPreviewOwner{};
		// Renderer key for the captured preview image.
		engine::core::Name ProceduralPreviewTexture{};
		// A replaced image and its successor can both be retired before the next
		// draw. New captures wait while either slot is held by main or platform draw
		// data.
		std::array<engine::core::Name, 2> RetiredProceduralPreviewTextures{};
		// Renderer handle used by the panel image widget.
		void *ProceduralPreviewHandle = nullptr;
		// Whether the preview slot should be refreshed.
		bool ProceduralPreviewWanted = false;
		// Whether old preview resources are waiting for draw-data retirement.
		bool ProceduralReleasePending = false;
		// Revision represented by the last rendered preview.
		uint32_t ProceduralRenderedRevision = 0;
		// Mesh represented by the last rendered preview.
		engine::ecs::Entity ProceduralRenderedMesh{};
		// Orbit angle represented by the last rendered preview.
		float ProceduralRenderedOrbit = 0.0f;
		// Material graph preview: the selected `MaterialGraph` on a turning
		// sphere (or cube or plane), drawn through the shared preview slot.
		bool ShowMaterialPreview = false;
		// Whether the preview slot should draw the graph this frame.
		bool MaterialPreviewWanted = false;
		// The graph shown: its world and entity.
		WorldId MaterialPreviewWorld{};
		engine::ecs::Entity MaterialPreviewGraph{};
		engine::core::Name MaterialPreviewName{};
		// 0 sphere, 1 cube, 2 plane.
		int MaterialPreviewShape = 0;
		// Turntable angle and whether it turns.
		float MaterialPreviewOrbit = 0.0f;
		bool MaterialPreviewTurning = true;
		// Captures alternate between two names, so the one on screen is never
		// the one being replaced; `MaterialPreviewShown` is which is displayed.
		std::array<engine::core::Name, 2> MaterialPreviewTextures{};
		int MaterialPreviewShown = -1;
		void *MaterialPreviewHandle = nullptr;
		// Frames since the last capture, so a capture waits for the draw data
		// holding the previous one to retire.
		uint32_t MaterialPreviewAge = 0;
		// Why the graph does not compile, or empty. What compiled last stays drawn.
		std::string MaterialPreviewError;
		// Whether the preview shapes are uploaded.
		bool MaterialPreviewMeshes = false;
		// Finds the graph the material panels show and compiles it when it, its
		// modules or the shown Material's keywords moved. Once a frame, whichever
		// panel asks first.
		//
		// @return Whether there is a graph.
		bool UpdateMaterialPreview();
		// Has the surface shader of `document` with `keywords` turned on made for the preview,
		// or says why not in MaterialPreviewError.
		void CompileMaterialPreview(
			engine::ecs::Store &store, const std::string &document, std::string_view keywords
		);
		// Takes that shader once it is there, and what was wrong with it.
		void PrepareMaterialPreview();
		// Draws the turning picture, at most `side` high.
		void DrawMaterialPreviewPicture(float side);
		// Draws the material preview panel.
		void DrawMaterialPreview();
		// Renders the graph into the preview slot and captures it.
		bool RenderMaterialPreviewSlot();
		// The Material Graph panel: the document as a canvas, over the same graph.
		bool ShowMaterialGraph = false;
		void DrawMaterialGraph();
		// Writes the panel's document to the graph. `finished` ends the change and
		// records it as one undo step.
		void WriteMaterialGraph(std::string text, bool finished);
		// Compiles the shaders the graph is drawn with into an `.ashader` and
		// names it on the graph. The local store gets the file when `toStore` is
		// set or the content is not memory-only.
		bool BakeMaterialGraphAsset(std::string &status, bool toStore = false);
		// Bakes the graph into the local store and publishes the store.
		bool PublishMaterialGraph(const std::string &hexSeed, std::string &status);

		// Draws the procedural panel and tracks preview changes.
		void DrawProceduralGeneration();
		// Applies pending procedural edits and preview work.
		void ApplyProceduralPending();
		// Renders the isolated preview into its texture slot.
		bool RenderProceduralPreviewSlot();
		// Releases the isolated preview and content, retiring its displayed image.
		// Returns false while draw data still holds all retirement slots.
		bool ReleaseProceduralPreview();
		// Cancels composer and procedural work associated with one retired world.
		void CancelPendingAuthoringActions(WorldId world);
		// Adds a texture to the bounded retirement handoff.
		bool RetireProceduralPreviewTexture(engine::core::Name texture);
		// Drops a retired texture after matching main and platform draw data finish.
		void ReleaseRetiredProceduralPreviewTexture(engine::core::Name texture);

		// Image Composer state belongs to this editor instance.
		//@{
		bool ShowImageComposer = false;
		std::unique_ptr<ImageComposerState> ImageComposer;
		void DrawImageComposer();
		void ReleaseImageComposerPreview();
		void ApplyImageComposerPending();
		// Shows the composer aimed at one image slot of the selection. A slot
		// holding a graph opens its script document or its saved project; any other
		// slot gets a new saved graph whose `imagegraph://` reference becomes its value.
		void OpenImageComposerFor(std::string_view property, std::string_view value);
		// The slot and value OpenImageComposerFor recorded, taken by the next DrawImageComposer.
		std::optional<std::pair<std::string, std::string>> ComposerOpen;
		// Acts on ComposerOpen; true when a new slot graph waits for its first publish and link.
		bool TakeImageComposerOpen();

		// The Asset Pipeline panel (`AssetPipeline.cpp`): a node canvas over the
		// selected world's bake pipelines. Save, Delete and Bake queue here and
		// `ApplyAssetPipelinePending` runs them outside `Universe::Enter`.
		bool ShowAssetPipeline = false;
		std::unique_ptr<AssetPipelineState> AssetPipeline;
		void DrawAssetPipeline();
		void ApplyAssetPipelinePending();
		void EnsureAssetPipelineState();

		// Opens the panel on a new starter pipeline of this name in the
		// selected world (`--asset-pipeline NAME`).
		void OpenAssetPipeline(const std::string &name, bool bake = false);
		void DrawImageGraphInstanceInputs(engine::ecs::Store &, Entity);
		// Input override edit queued for application to an instance.
		// Defined in `src/EditorState.hpp`.
		struct PendingImageGraphInput;
		std::vector<PendingImageGraphInput> ImageGraphInputEdits;
		// Composer outputs queued for the selected instances; applied as one undo step.
		struct PendingComposerApply {
			// World containing the selected instances.
			WorldId World;
			// Instances receiving the composer outputs.
			std::vector<Entity> Instances;
			// One image property each, in order.
			std::vector<ImageComposerAssignment> Assignments;
		};
		PendingComposerApply ComposerApply;
		// Composer graph waiting to be written into the selected ImageGraph.
		struct PendingComposerExport {
			WorldId World;
			Entity Instance;
			std::string Document;
		};
		std::optional<PendingComposerExport> ComposerExport;
		uint64_t ComposerInstanceSerial = 0;

		//@}

		// Native and script plugins have separate ownership. `Plugins` is only
		// the stable presentation order consumed by the toolbar and manager.
		PluginBindingRegistry StudioPluginBindings;
		// Cpp plugins kept in their declared order.
		std::vector<LoadedCppPlugin> CppPlugins;
		// Script plugins kept in their declared order.
		std::vector<LoadedPlugin> ScriptPlugins;
		// Plugins kept in their declared order.
		std::vector<PluginPresentation *> Plugins;
		// Playtest plugin sets kept in their declared order.
		std::vector<std::unique_ptr<PluginRuntimeSet>> PlaytestPluginSets;
		// Latest seen cpp plugin registry revision observed by this object.
		uint64_t SeenCppPluginRegistryRevision = 0;

		// What the port field holds while somebody is editing it.
		//
		// **Separate from `Settings.ControlPort`, which is what the editor
		// starts with.** A half-typed number must not be the port a restart
		// would use, and `Settings.ControlPort` is negative for "do not listen"
		// - a state a text field cannot express while it is being typed in.
		int ControlPortField = engine::control::DEFAULT_PORT;

		// The editor's own delivery client, built from `Content`.
		//
		// **Without sources when the settings are not valid**, which is an ordinary
		// state and not an error: an editor with no publisher key configured has a
		// source list and no trust, so it reads only the assets shipped with the
		// program.
		std::unique_ptr<engine::delivery::AssetClient> ContentClient;

		// The same client when it has sources to fetch from, else nullptr.
		engine::delivery::AssetClient *SourcedContentClient() const;

		// The other direction. Absent when no source has the write role.
		//
		// **Built even when `ContentClient` is not.** An uploader verifies nothing,
		// so it needs no publisher key - and seeding an origin is exactly the
		// case where no manifest has been signed yet.
		std::unique_ptr<engine::delivery::Uploader> ContentUploads;

		// Seconds since the editor started, for the sample ring's timestamps.
		//
		// Accumulated from frame times rather than read from a clock, which is
		// `NetworkSamples`' rule and is what lets a suite state a window.
		double ContentSeconds = 0.0;

		// The last few seconds of transfer, for the rate rows.
		NetworkSamples ContentSamples;

		// What the last upload, download or rebuild said.
		std::string ContentStatus;

		// Assets asked for and not yet arrived.
		std::vector<PendingDownload> Downloads;

		// What the person typed into the fetch field.
		char DownloadName[256] = {};

		// How many files the last upload queued, for the progress line.
		size_t UploadQueued = 0;

		// What crosses between worlds. See `DrawBus`.
		bool ShowBus = false;

		// The world shown by Explorer, or every world when invalid.
		WorldId ExplorerWorld;

		// What the Find panel was asked for. Every field is optional and an
		// empty one is "do not filter on this" rather than "match nothing".
		FindQuery Find;

		// What matched. Class/name-only predicates reuse this display copy after
		// validating a full live-name fingerprint; computed predicates stay live.
		std::vector<FindResult> FindResults;
		// Newline labels need the original variable-height row submission.
		bool FindUniformRows = true;
		// Font-dependent label extent retained between unchanged searches.
		struct FindDisplay {
			// Font whose metrics produced the label extent.
			const void *Font = nullptr;
			// Font bake identity used to measure labels.
			uint32_t FontBake = 0;
			// Effective font size used to measure labels.
			float FontSize = 0;
			// Widest formatted Name/Class label, excluding the leading spacing.
			float MaximumTextWidth = 0;
			// A result rebuild invalidates the retained label extent.
			bool Dirty = true;
		};
		// Metrics for the current search result labels.
		FindDisplay FindRows;
		// Query that produced `FindResults`.
		FindQuery LastFind;
		// Explorer world used to produce `FindResults`.
		WorldId LastFindWorld;
		// Fingerprint of the matching worlds' entity names and classes.
		uint64_t FindFingerprint = 0;
		// Whether the cached fingerprint can validate the current result list.
		bool FindFingerprintReady = false;

		// Whether the walk stopped early. Reported, never silent.
		bool FindTruncated = false;

		// The most results the panel will collect in one pass.
		//
		// A predicate matching everything in a large place would otherwise build
		// a list nobody can scroll and spend a frame doing it. The number is a
		// bound on the work, not a claim about how many exist - which is why the
		// panel says it stopped.
		static constexpr size_t FIND_LIMIT = 500;

		// Which script is spending the tick. See `DrawScriptProfile`.
		bool ShowScriptProfile = false;

		// Narrows the Script Profiler's top-level script list. This is editor
		// state, not runtime profiling state, so stopping a run leaves a useful
		// query ready for the next one.
		std::array<char, 128> ScriptProfileFilter{};

		// Whether source samples are shown as their call hierarchy rather than a
		// sortable flat table, and which source the folds window narrows to.
		bool ScriptProfileHierarchy = false;
		// Whether show script folds.
		bool ShowScriptFolds = false;
		// Script profile source kept in their declared order.
		std::array<char, 256> ScriptProfileSource{};

		// Which native bindings a script called in the last completed frame.
		bool ShowScripting = false;

		// Narrows the native binding rows in the Scripting frame graph.
		std::array<char, 128> ScriptingFilter{};

		// What has changed since the file was written. See `DrawDiff`.
		bool ShowDiff = false;

		// The last comparison. Rebuilt on demand rather than every frame: it
		// re-serialises the whole game, which is not a per-frame cost.
		std::vector<DiffLine> DiffRows;

		// Why the comparison could not be made, or empty.
		std::string DiffError;

		// Whether the alignment was abandoned for size. Reported, never silent.
		bool DiffCoarse = false;

		// Whether the live comparison has run for `GamePath`.
		bool DiffLoaded = false;

		// Timestamped saves discovered beside the current game.
		std::vector<SavedChange> SavedChanges;

		// Which saved change the panel is showing.
		int SavedChangeSelection = 0;

		// The game the saved list belongs to. A Save As invalidates it.
		std::filesystem::path SavedChangesFor;

		// Records skipped while scanning, summarized for the panel.
		std::string SavedChangesError;

		// The selected saved record's diff, cached until selection changes.
		std::vector<DiffLine> SavedDiffRows;
		// Source and coarse-mode flag for the cached diff.
		//@{
		std::filesystem::path SavedDiffSource;
		bool SavedDiffCoarse = false;
		//@}

		// Breakpoints and the captured stacks. See `DrawDebugger`.
		bool ShowDebugger = false;

		// What the debugger's add-breakpoint row holds.
		//@{
		std::string BreakSource;
		int BreakLine = 1;
		int BreakEndLine = 0;
		//@}

		// What a new breakpoint does, and which of its hits it acts on.
		//@{
		bool BreakCaptures = true;
		bool BreakProfiles = false;
		bool BreakStops = false;
		// The line a span was started on from the gutter, and its script.
		std::string SpanSource;
		int SpanLine = 0;
		int BreakSkip = 0;
		int BreakEvery = 1;
		int BreakLimit = 0;
		//@}

		// The breakpoints, held here rather than on a runtime.
		//
		// **A Stop destroys every runtime, and breakpoints must not go with
		// them.** They belong to the person debugging, not to the VM that
		// happens to be alive - and re-typing every line number after each Play
		// is how a debugger stops being used. `BeginRun` hands this list to each
		// new runtime; the hits stay per-run, because a hit describes one
		// execution and showing an old one against a new run would be a lie
		// about when it happened.
		//
		// Not written to disk. A breakpoint is a today problem, and a file of
		// stale ones pointing at lines that have moved is worse than none.
		engine::script::Debugger Breakpoints;

		// How many clients a Play run admits.
		//
		// **One is the default because one is what a scene author wants**, and
		// every extra client is a whole world: its own store, its own replica
		// and its own turn in the render round robin. Two is what somebody
		// reaches for when a bug only happens with company, which is most
		// replication bugs.
		int PlayClients = 1;

		// The most clients Play will admit at once.
		//
		// A bound rather than a slider to infinity: each client costs a world,
		// and the failure mode of asking for forty is an editor that stops
		// responding rather than an error.
		static constexpr int MAXIMUM_PLAY_CLIENTS = 4;

		// The most `--play-clients` admits. A stress run asks for more company
		// than the menu offers, and has no window to stop responding.
		static constexpr int MAXIMUM_COMMAND_LINE_PLAY_CLIENTS = 16;

		// --- the debug panels -------------------------------------------------
		//
		// Ordinary imgui windows reading the same profiler data as the client's
		// overlay. The Profilers menu owns visibility; the client's F3/F4/F5 are gameplay
		// controls.

		//@{
		bool ShowStatistics = false;
		bool ShowFrameGraph = false;
		bool ShowGpuFrameGraph = false;
		bool ShowGpuTraffic = false;
		// How many more frames an explicit `--graph` should select the dock tab.
		// A few frames outlast the first-run dock rebuild, as `FocusWorlds` does.
		int FocusFrameGraphFrames = 0;

		// Where the live bytes are, and whether they are climbing.
		//
		// **A separate panel from the frame graph rather than a tab in it**,
		// unlike the client's overlay, because in the editor there is room for
		// both at once and the two are read together: a frame that got slower
		// and a heap that got larger at the same moment is one finding, and
		// alternating between two tabs to see it is how somebody misses it.
		//
		// @since v0.18
		bool ShowHeap = false;
		// @since v0.26
		bool ShowGpuHeap = false;

		// Call stack and breakpoints watch panels.
		// @since v0.20
		bool ShowCallStack = false;
		bool ShowBreakpointsWatch = false;
		// @since v0.28
		bool ShowBreakpointHistory = false;
		//@}

		// Frame times, sampled every frame so the panel has history the moment
		// it is opened rather than starting empty.
		engine::render::FrameStatistics Statistics;

		// Global and per-viewport slowly sampled status counters.
		//@{
		StatusBarSnapshot StatusBar;
		std::vector<StatusBarSnapshot> ViewportStatistics;
		//@}

		// What the frame-graph panel is showing, and when it changes.
		//
		// **A live flame graph is unreadable for the one job it has.** The
		// spans redraw sixty times a second, so a bar worth looking at is gone
		// before the pointer reaches it and a number worth reading has changed
		// by the time it is read. Three controls fix that, and they are three
		// rather than one because they answer different questions: freeze what
		// is on screen now, look less often, or look at what is typical rather
		// than at whichever frame happened to be last.
		struct FrameGraphView : FrameGraphDisplay {
			// Timing snapshots and their headline counters stop sampling while set.
			// Cache decisions continue collecting with their own sampled display.
			bool Paused = false;

			// The world that was on screen when the shown frames were published, and
			// when that was, on the editor's clock. A paused graph names both.
			std::string TakenWorld;
			double TakenSeconds = 0.0;

			// Index into `FRAME_GRAPH_INTERVALS`. Zero means every frame.
			int Interval = 0;

			// How an interval chooses its coherent published frame. Latest preserves
			// the old sampled-frame behaviour; average is a structural mean.
			DiagnosticAggregation Mode = DiagnosticAggregation::Latest;

			// Reads frames on whichever thread finishes them and publishes ready
			// displays into this view. Created when the panel first draws.
			std::shared_ptr<FrameGraphSampler> Sampler;
			// Whether the sampler has been taking frames since the last repaint.
			bool Sampling = false;

			// Latest image graph evaluation totals included in this view.
			engine::render::ImageGraphStatistics ImageGraphProfile{};
			// Time the next image graph profile snapshot is due.
			double NextImageGraphProfile = 0.0;

			// Re-rooted copy drawn after a flame-graph bar is selected.
			//@{
			std::vector<DiagnosticSpan> FocusedSpans;
			std::vector<uint32_t> FocusedRows;
			std::vector<uint32_t> FocusedSourceIndices;
			uint32_t FocusRoot = engine::core::FrameGraph::NO_PARENT;
			uint32_t FocusedDisplayRows = 0;
			FlameCache FocusedFlame;
			//@}

			// Set when a filter or `Spans` itself changed here, so the display is
			// rebuilt before it is drawn.
			bool DisplayDirty = true;
			// Row indices keep table sorting out of the captured hierarchy.
			std::vector<size_t> TableOrder;
			// Rebuilt after a new display snapshot or changed table sort specs.
			bool TableOrderDirty = true;
			// Categories seen since the panel opened, so their switches keep their
			// places when one is missing from a frame.
			uint32_t SeenCategories = 0;

			engine::render::FrameSummary PresentationSummary{};
			size_t DroppedGpuMarks = 0;
			bool HasPresentationSummary = false;

			// --- the scheduler ------------------------------------------------
			//
			// Rules that stop the graph on the frame that meets them. Edited
			// here and pushed to `FrameGraph::SetTriggers`, which is where they
			// are evaluated - a rule tested by this panel would sample four
			// times a second and miss the one frame it was written for.

			// The armed rules, in the order they were written.
			std::vector<engine::core::FrameTrigger> Triggers;

			// What fired, copied out of the latch when the pause was taken.
			//
			// Copied rather than pointed at: the panel says what fired for as
			// long as it stays paused, and `ClearTrigger` runs the moment the
			// pause is released.
			engine::core::FrameTriggerHit Fired;

			// Whether this pause was taken by a rule rather than by the button.
			bool PausedByRule = false;

			// Show cache decisions instead of elapsed spans. Hits have no useful
			// duration, so placing them in the timing flame graph would invent a
			// cost and obscure the question this view answers.
			bool ShowCascadedCaches = false;

			// The viewport whose cache tree is selected. Independent of the
			// renderer's round-robin cursor so the table does not switch subjects
			// every frame when several panels are open.
			size_t CacheViewport = 0;
			// Sampling changes diagnostic text at 4 Hz without changing live
			// collection.
			engine::render::PresentationCacheProfile CacheProfile;
			// Separate sampled row order for viewport and host tables.
			std::array<std::vector<size_t>, 2> CacheOrder;
			// Profile revision used to build each table's row order.
			std::array<uint64_t, 2> CacheOrderRevision{};
			// Increments when a new cache profile sample invalidates table ordering.
			uint64_t CacheProfileRevision = 0;
			// Effective pass inputs and submitted work from the selected view, sampled
			// together.
			engine::render::PassActivity CachePassActivity;
			// Submitted work reported for the sampled viewport.
			engine::render::FrameResult CacheRecording;
			// ImGui time when the next cache profile sample is due.
			double NextCacheProfile = 0.0;
			// Viewport represented by the sampled profile and recording metadata.
			size_t SampledCacheViewport = SIZE_MAX;
		};

		// The rows of a frame report that the graphs do not hold: the focused
		// world's systems and the process's counters over the last ten frames,
		// and the heap over its last ten samples. Filled while a graph runs.
		engine::core::FrameRowWindow ReportSystems;
		engine::core::FrameRowWindow ReportCounters;
		engine::core::HeapWindow ReportHeap;
		// Where the last report went, shown until `FrameReportNoteUntil` (imgui time).
		std::string FrameReportNote;
		double FrameReportNoteUntil = -1.0;

		// What the frame-graph panel is showing. Held across frames, which is
		// what `DiagnosticSpan` exists for.
		FrameGraphView FrameGraphState;

		// The GPU FrameGraph panel's view, its last drain, and the newest
		// device frame from it as spans. Its switches feed
		// `core::GpuFrameGraph` and the renderer's timing tier each frame.
		FrameGraphView GpuFrameGraphState;
		engine::core::GpuFrameSample GpuSample;
		std::vector<engine::core::FrameSpan> GpuFrameSpans;
		bool GpuFrameGraphEnabled = true;
		bool GpuFrameGraphPrecise = false;
		// Holds the GPU Traffic panel's last reading while recording carries on.
		bool GpuTrafficPaused = false;

		// Whether each profiling panel drew its body last frame: open and not
		// a hidden dock tab. Recording follows these, not the Show flags, so a
		// panel tucked behind another tab costs nothing.
		bool FrameGraphVisible = false;
		bool GpuFrameGraphVisible = false;
		bool GpuTrafficVisible = false;
		bool HeapVisible = false;
		bool GpuHeapVisible = false;

		// What the heap panel is showing, refreshed when a reading is taken
		// rather than when the panel repaints.
		//
		// **Because fitting a slope is a pass over the whole retained window.**
		// The editor repaints at the display's rate and a reading is taken once
		// a second, so doing this on the drawing path would run the fit sixty
		// times for every sample it had to fit.
		//
		// @since v0.18
		struct HeapView {
			// Valid Sort Column values.
			enum class SortColumn : uint8_t {
				Tag,
				Live,
				Self,
				Blocks,
				Growth,
			};

			// The tag tree flattened for drawing, heaviest child first.
			std::vector<engine::core::HeapTreeRow> Rows;

			// The growth report, steepest slope first.
			std::vector<engine::core::HeapGrowth> Growth;

			// Live megabytes per retained reading, oldest first - the shape
			// `ImGui::PlotLines` takes directly. Megabytes rather than bytes
			// because a float loses whole kilobytes above sixteen million and
			// the plot is read as a shape.
			std::vector<float> Plot;

			// The process totals, as of the reading `Plot` ends on.
			engine::core::HeapTotals Totals;

			// Seconds the plot and the growth figures cover.
			double HistorySeconds = 0.0;
			// The retained sampler window and how it is selected. These are read only
			// when a new one-second heap sample arrives.
			int Interval = 3;
			// Optional exact retained window. Zero keeps the selected preset.
			int WindowMilliseconds = 0;
			// Selected mode.
			DiagnosticAggregation Mode = DiagnosticAggregation::Latest;
			// Duration in seconds for last sample.
			double LastSampleSeconds = -1.0;
			// Selected sort.
			SortColumn Sort = SortColumn::Live;
			// Whether sort ascending.
			bool SortAscending = false;
		};

		// What the heap panel is currently drawing.
		HeapView HeapState;

		// The CPU Heap panel's switches. `Enabled` off stops every reading;
		// `Precise` reads the allocator tag tree instead of the coarse figures.
		bool HeapEnabled = true;
		bool HeapPrecise = true;

		// The CPU Heap panel's coarse readings, one a second.
		struct CoarseHeapView {
			// One world's ECS storage at the newest reading.
			struct World {
				std::string Name;
				size_t Entities = 0;
				size_t ResidentBytes = 0;
			};
			std::vector<World> Worlds;
			// Process resident MiB per reading, oldest first.
			std::vector<float> ResidentPlot;
			uint64_t ResidentBytes = 0;
			uint64_t PeakResidentBytes = 0;
			double NextSample = 0.0;
		};
		CoarseHeapView CoarseHeap;

		// The GPU Heap panel: switches, the coarse totals over time, and the
		// precise per-tag rows.
		struct GpuHeapView {
			bool Enabled = true;
			bool Precise = false;
			engine::render::GpuMemoryStatistics Totals;
			std::vector<float> LivePlot;
			std::vector<float> BufferPlot;
			std::vector<float> TexturePlot;
			std::vector<engine::render::GpuMemoryTag> Tags;
			double NextSample = 0.0;
		};
		GpuHeapView GpuHeapState;

		// Whether the next frame rebuilds the default arrangement. Set from the
		// View menu and acted on at the top of the frame, because rearranging a
		// dockspace's nodes from inside a menu is rearranging the tree that is
		// being walked.
		bool ResetLayout = false;

		// Startup repair belongs to this editor, not to the lifetime of the process.
		bool DockLayoutInitialized = false;

		// What the panels asked for this frame, applied by
		// `ApplyPendingActions` once every `Universe::Enter` has been left.
		//
		// **A slot each rather than a queue**, because two of the same action in
		// one frame is a double click rather than two intentions - and the last
		// one is the one somebody meant.
		//@{
		PendingInsertAction PendingInsert;
		PendingReparentAction PendingReparent;
		PendingRenameInstanceAction PendingRenameInstance;
		PendingMoveAction PendingMove;
		PendingScriptAction PendingOpenScript;
		WorldId PendingRemoveWorld;
		//@}
		// Where the keybind table is read from and written back to.
		//
		// Beside the binary with the layout ini, so a launcher's working
		// directory cannot move somebody's keys. See `Keybinds::Load`.
		std::filesystem::path KeybindPath;

		// A world the Worlds panel asked to make active, applied after it draws.
		WorldId PendingActivate;

		// A client action deferred until plugin and world callbacks return.
		enum class PendingClientAction { None, Stop, Remove };
		// One queued run or client change, or a request to stop every run.
		struct PendingRunAction {
			// The target world, ignored when stopping all runs.
			WorldId World;
			// The requested mode, ignored when stopping all runs.
			RunMode Mode = RunMode::Edit;
			// Whether this request stops every run.
			bool All = false;
			// The queued client operation, if any.
			PendingClientAction Client = PendingClientAction::None;
			// Replica store incarnation, to reject a reused world slot.
			uint64_t ClientIdentity = 0;
		};
		// Queues one run-mode change unless an identical one is already waiting,
		// so a request retried on every pass does not pile up.
		void QueueRunOnce(WorldId world, RunMode mode);
		// Run requests in arrival order, applied outside world and plugin callbacks.
		std::deque<PendingRunAction> PendingRuns;
		// Requests admitted to the current owner-loop pass.
		std::deque<PendingRunAction> ReadyRuns;
		// Replica removal currently executing, retained during its callbacks.
		uint64_t ActiveClientRemoval = 0;
		// Prevents nested drains while a request invokes callbacks.
		bool ApplyingRunActions = false;
		// The world queued for duplication.
		WorldId PendingDuplicateWorld;
		// The world queued as a teleport destination.
		WorldId PendingTeleport;

		// A world whose state a menu asked to change, and what to. Both, so
		// that Open and Close are one queued action rather than two flags that
		// can disagree.
		//@{
		WorldId PendingWorldState;
		engine::world::WorldState PendingWorldStateTo = engine::world::WorldState::Active;
		//@}

		// A world a menu asked to rename, and what to.
		//@{
		WorldId PendingRenameWorld;
		std::string PendingRenameTo;
		//@}
		// A camera-view request and the world and viewport that owned the menu.
		// A null camera means stop following, rather than no request.
		//@{
		Entity PendingLookThrough;
		Entity PendingLookThroughPrevious;
		WorldId PendingLookThroughWorld;
		size_t PendingLookThroughViewport = 0;
		std::string PendingLookThroughTitle;
		bool PendingLookThroughSet = false;
		//@}

		// An instance a menu asked the viewport to frame, and the world it is
		// in. Queued rather than acted on where it is asked, for every other
		// pending action's reason: the menu is drawn inside a panel walk and
		// moving a camera from there moves the eye the walk is already using.
		//@{
		WorldId PendingZoomWorld;
		Entity PendingZoomTo;
		WorldId PendingZoomSelectionWorld;
		std::vector<Entity> PendingZoomSelection;
		//@}

		// Captures the world and selection when a context action is requested.
		//@{
		struct PendingSelectionAction {
			// The world containing the captured instances.
			WorldId World;
			// The instances selected when the action was requested.
			std::vector<Entity> Instances;
		};
		// The queued duplication, if any.
		PendingSelectionAction PendingDuplicate;
		// The queued deletion, if any.
		PendingSelectionAction PendingDelete;
		//@}

		// The scene the rename prompt is for, and whether it is open. Held
		// apart from `PendingRenameWorld` because the prompt spans frames and
		// the action is applied on exactly one.
		//@{
		WorldId RenamingWorld;
		bool AskingRenameWorld = false;
		//@}

		// The explorer's recursion buffer, shared by every level of one walk.
		//
		// One cached instance count per scene. See `InstanceCountOf`.
		struct InstanceCount {
			// The scene it counted.
			WorldId World;

			// How many instances it held.
			size_t Count = 0;

			// When the count was taken, on the frame clock.
			double Taken = 0.0;
		};

		// One row per world, refreshed on a timer rather than every frame - a
		// count is a walk, and nobody reads it sixty times a second.
		std::vector<InstanceCount> InstanceCounts;

		// --- the world lifecycle ----------------------------------------------

		// When a world last had a reason to be running.
		struct WorldLife {
			// Which world this is about.
			WorldId World;

			// Frame-clock time of the last activity: an arrival, an occupant,
			// or somebody looking at it.
			double LastActivity = 0.0;
		};

		// One record per world the lifecycle is watching.
		std::vector<WorldLife> Lives;

		// Whether worlds close themselves when nobody is in them.
		//
		// Off would mean a universe of subareas ticking all of them forever,
		// which is the thing `WorldState::Suspended` exists to prevent - but it
		// is a policy, and an author debugging a world that keeps closing under
		// them needs a way to stop it.
		// Whether the idle policy may suspend and resume worlds at all.
		//
		// Off is what an author wants while debugging one scene: a world that
		// closed under them mid-investigation would look like the bug.
		bool AutoManageWorlds = true;

		// How long a world with nobody in it keeps ticking before it closes.
		//
		// Five minutes by default, which is Roblox's own place-shutdown grace
		// and long enough that an author who walked away from one subarea to
		// build in another does not come back to a stopped clock. Set from
		// `Options::IdleCloseSeconds`.
		//
		// **Capped at `world::MAXIMUM_IDLE_LIMIT_SECONDS`**, which the decision
		// clamps to anyway - so the slider stops where the policy does rather
		// than offering a number that would be quietly ignored.
		float IdleCloseSeconds = 300.0f;

		// Whether an empty world waits, closes at once, or never closes.
		//
		// **`Never` is what an author building a world full of NPCs wants**, and
		// it is a separate answer from a very long timeout on purpose - see
		// `world::IdleSleep`.
		engine::world::IdleSleep IdleSleepMode = engine::world::IdleSleep::Timeout;

		// Which world the studio's player token is in.
		//
		// **The editor's own notion of "where somebody is", and it is not a
		// character.** There is no player instance in this program; what the
		// lifecycle needs is one authoritative answer to "is this world
		// occupied", and a token the editor moves is one it cannot get wrong.
		// A script's own teleports are picked up separately, through the
		// destination's inbox.
		WorldId PlayerWorld;

		// Whether the last `Simulate` reached `Universe::Tick`.
		//
		// **The universe cannot be asked this and no world's state carries
		// it.** `SyncWorldStates` leaves every world `Active` when nothing is
		// running - deliberately, so an author back in Edit does not find their
		// scenes marked stopped - while `Simulate` returns before the tick.
		// `Present` needs to tell those apart to pick an interpolation alpha,
		// and `studio::PresentationAlpha` is where that is decided.
		bool Advancing = false;

		// Whether the editor's own loop is still going, and what the last frame
		// through it did.
		//@{
		bool Running = false;
		bool ShutdownInProgress = false;
		bool ShutdownPending = false;
		size_t DeleteActionDepth = 0;
		// Roots currently being announced, used to join reentrant deletes to their
		// history.
		std::vector<std::pair<WorldId, Entity>> ActiveDeleteRoots;
		int64_t FramesDrawn = 0;
		engine::render::FrameResult LastFrame;
		float PresentationDeltaSeconds = 0.0f;
		//@}

		// The viewport whose GUI changed under interaction this frame, drawn
		// next ahead of the turn order, and whether last frame was such a turn.
		std::optional<size_t> GuiRedrawViewport;
		bool GuiRedrawServed = false;
		// World and runtime incarnations owned by each viewport router.
		//@{
		std::vector<uint64_t> GuiRouterStoreIdentities;
		std::vector<uint64_t> GuiRouterRuntimeIdentities;
		//@}
	};

	// Every world a new game may open with, in the order the Preferences page
	// lists them.
	//
	// **A free function over a table rather than thirteen members**, so the set
	// grows by adding a row rather than by editing `Editor::NewGame`. See the
	// definition in `Editor.cpp` for what a row means and why the keys are
	// fixed.
	const std::array<Editor::DefaultWorldEntry, 24> &DefaultWorldCatalogue();

	// Lays the default place's floor: an anchored 512 by 1 by 512 `Part` named
	// `Baseplate` in Workspace, its top face at y = 0. Installs the services
	// first if the world has none.
	//
	// @param store The world to furnish.
	// @return The baseplate, or a null entity when the store refused a part.
	engine::ecs::Entity LayBaseplate(engine::ecs::Store &store);
} // namespace studio
