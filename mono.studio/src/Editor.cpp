#include "AssetPipeline.hpp"
#include "DockLayout.hpp"
#include "FrameGraphSnapshot.hpp"
#include "ImageComposer.hpp"
#include "ProceduralPanel.hpp"
#include "StartupWindow.hpp"
#include "StreamedWorlds.hpp"

#include <engine/assets/Bundle.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/GpuTraffic.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/Presentation.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/game/ScriptNetwork.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/Settings.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/DeviceLoss.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/VectorField.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/ui/Fonts.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <SDL3/SDL.h>

#include <studio/ProceduralEditor.hpp>
// `Log.hpp` forward-declares `spdlog::logger` so that the rest of the tree does
// not acquire spdlog for the sake of a log macro. This file is one of the two
// that genuinely wants the type - `PanelSink` below installs itself into
// `Log::Logger().sinks()` - so it completes it here. `logger.h` rather than
// `spdlog.h`: the whole front end is not needed to reach a sink list.
#include "DataFactoryHost.hpp"
#include "EditorState.hpp"
#include "ExternalEditor.hpp"
#include "InterfacePreview.hpp"
#include "PlayedInput.hpp"
#include "SourceEditor.hpp"
#include "WeatherAudio.hpp"

#include <spdlog/logger.h>
#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <client/Screenshot.hpp>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <imgui.h>
#include <memory>
#include <mutex>
#include <network/Advert.hpp>
#include <optional>
#include <sstream>
#include <studio/Editor.hpp>
#include <studio/Keybinds.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Presentation.hpp>
#include <studio/RojoSync.hpp>
#include <studio/TeamCreate.hpp>
#include <studio/Termination.hpp>
#include <studio/Widgets.hpp>
#include <unordered_map>
#include <unordered_set>

namespace studio {

	using engine::core::CFrame;

	void ViewportDiagnostics::ApplyCameraFrames(
		engine::render::View &view,
		const engine::core::CFrame &inspectionFrame,
		const engine::core::CFrame &behaviourFrame
	) const {
		view.CameraFrame = inspectionFrame;
		const bool sameFrame = behaviourFrame.Position == inspectionFrame.Position &&
							   behaviourFrame.QuaternionX == inspectionFrame.QuaternionX &&
							   behaviourFrame.QuaternionY == inspectionFrame.QuaternionY &&
							   behaviourFrame.QuaternionZ == inspectionFrame.QuaternionZ &&
							   behaviourFrame.QuaternionW == inspectionFrame.QuaternionW;
		if (sameFrame) {
			view.VisibilityFrame.reset();
		} else {
			view.VisibilityFrame = behaviourFrame;
		}
	}
	using engine::core::LogLevel;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Phase;
	using engine::ecs::Scheduler;
	using engine::ecs::Store;
	using engine::world::WorldSettings;
	using engine::world::WorldStatus;

	namespace {
		// How many lines the output panel keeps.
		//
		// Bounded rather than unbounded, because a script erroring every tick
		// at sixty ticks a second fills memory in an afternoon - and the last
		// thousand lines are the ones anybody reads.
		constexpr size_t OUTPUT_LIMIT = 1024;

		// The longest the loop waits between turns. Native input wakes it at
		// once, and the next image and the next simulation tick set their own
		// deadlines (`LoopWaitMilliseconds`), but the control socket and
		// plugins are polled and have neither, so this bounds how long they
		// wait for a turn.
		constexpr Sint32 MAXIMUM_EVENT_WAIT_MILLISECONDS = 8;

		// The name a brand-new game and its first world take.
		constexpr std::string_view DEFAULT_GAME = "Untitled";
		constexpr std::string_view DEFAULT_WORLD = "Start";

		// The worlds a new game opens with. See `Editor::NewGame` for why there
		// is more than one of them and why they are these.
		constexpr std::string_view SKYGRID_WORLD = "SkyGrid";
		constexpr std::string_view MIRROR_WORLD = "Mirrors";
		constexpr std::string_view ASSETS_WORLD = "Assets";
		constexpr std::string_view SLIDE_WORLD = "Slide";
		constexpr std::string_view PORTAL_WORLD = "Portals";
		constexpr std::string_view TUNNELS_WORLD = "Tunnels";

		std::filesystem::path CreateExportStaging(const std::filesystem::path &destination) {
			static uint64_t serial = 0;
			const std::filesystem::path parent =
				destination.parent_path().empty() ? std::filesystem::path(".") : destination.parent_path();
			std::error_code failure;
			std::filesystem::create_directories(parent, failure);
			if (failure) {
				return {};
			}
			for (size_t attempt = 0; attempt < 64; attempt++) {
				const std::filesystem::path candidate =
					parent / (".atomic-export-staging-" + std::to_string(++serial));
				if (std::filesystem::create_directory(candidate, failure)) {
					return candidate;
				}
				failure.clear();
			}
			return {};
		}

		struct PublishedPath {
			std::filesystem::path Destination;
			std::filesystem::path Backup;
			bool Replaced = false;
		};

		bool PublishExportTree(
			const ExportRequest &request,
			const std::filesystem::path &staging,
			engine::game::ProjectValidationReport &report
		) {
			std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moves;
			const std::filesystem::path document = staging / request.Destination.filename();
			if (request.Product == engine::game::ExportProduct::WorldFile) {
				if (std::filesystem::exists(staging / "assets")) {
					moves.emplace_back(staging / "assets", request.Destination.parent_path() / "assets");
				}
			} else {
				const std::filesystem::path worlds =
					staging / (request.Destination.stem().string() + ".worlds");
				if (std::filesystem::exists(worlds)) {
					moves.emplace_back(
						worlds,
						request.Destination.parent_path() / (request.Destination.stem().string() + ".worlds")
					);
				}
				if (std::filesystem::exists(staging / "assets")) {
					moves.emplace_back(staging / "assets", request.Destination.parent_path() / "assets");
				}
			}
			moves.emplace_back(document, request.Destination);

			std::vector<PublishedPath> published;
			std::error_code failure;
			for (const auto &[source, destination] : moves) {
				PublishedPath row{
					.Destination = destination,
					.Backup = {},
					.Replaced = false,
				};
				if (std::filesystem::exists(destination, failure)) {
					if (!request.ReplaceExisting) {
						report.Add(
							"export.destination.exists",
							engine::game::ProjectFindingSeverity::Error,
							"export",
							destination.string(),
							"destination or export sidecar exists and replacement was "
							"not requested"
						);
						failure.clear();
						break;
					}
					row.Backup = destination.string() + ".previous";
					if (std::filesystem::exists(row.Backup, failure)) {
						report.Add(
							"export.destination.backup",
							engine::game::ProjectFindingSeverity::Error,
							"export",
							row.Backup.string(),
							"recoverable replacement backup already exists"
						);
						break;
					}
					std::filesystem::rename(destination, row.Backup, failure);
					if (failure) {
						break;
					}
					row.Replaced = true;
				}
				std::filesystem::rename(source, destination, failure);
				if (failure) {
					if (row.Replaced) {
						std::error_code ignored;
						std::filesystem::rename(row.Backup, destination, ignored);
					}
					break;
				}
				published.push_back(std::move(row));
			}

			if (!failure && published.size() == moves.size()) {
				return true;
			}
			for (auto row = published.rbegin(); row != published.rend(); ++row) {
				std::error_code ignored;
				std::filesystem::rename(row->Destination, staging / row->Destination.filename(), ignored);
				if (row->Replaced) {
					std::filesystem::rename(row->Backup, row->Destination, ignored);
				}
			}
			if (report.Passed()) {
				report.Add(
					"export.publish.failed",
					engine::game::ProjectFindingSeverity::Error,
					"export",
					request.Destination.string(),
					"could not publish the staged export"
				);
			}
			return false;
		}

		// **The pair, and they are a pair on purpose.** A teleport needs
		// somewhere to go, and until v0.14 there were five worlds a player could
		// not be in - no characters, so no players, so a `TeleportService` with
		// one destination would have been a delete. These two are the smallest
		// arrangement where pressing Play, walking onto a pad and arriving
		// somewhere else is a thing an author can do without writing anything.
		constexpr std::string_view PLAYGROUND_WORLD = "Playground";
		constexpr std::string_view ARENA_WORLD = "Arena";

		// **The second pair, and it demonstrates the other kind of crossing.**
		// The pads above move a player between worlds by standing on a tile;
		// these move one by walking through a wormhole doorway.
		//
		// Two worlds rather than one scene with two panes, because what is being
		// shown is a live destination: `ImmersivePortals.luau` holds both awake
		// so neither is a frozen picture of the other. See its header for which
		// half of "cross-world" is finished and which is the renderer's.
		constexpr std::string_view IMMERSIVE_ONE = "immersive-portals-demo-1";
		constexpr std::string_view IMMERSIVE_TWO = "immersive-portals-demo-2";

		// `Teleport.luau` reads these names to know which of its places it is.
		constexpr std::string_view TELEPORT_LOBBY = "TeleportLobby";
		constexpr std::string_view TELEPORT_ARENA = "TeleportArena";

		// Four worlds joined pairwise by six wormhole doorways, three in each.
		// `WormholeHub.luau` reads these names to pick its place and its peers.
		constexpr std::string_view HUB_MEADOW = "hub.meadow";
		constexpr std::string_view HUB_DUNES = "hub.dunes";
		constexpr std::string_view HUB_LAGOON = "hub.lagoon";
		constexpr std::string_view HUB_STARFIELD = "hub.starfield";
	} // namespace

	// --- the worlds a new game may open with ----------------------------------
	//
	// **A table rather than a function body, and that is the whole change.** The
	// worlds below used to be twenty `AddWorld`/`Enter` pairs written out in
	// `NewGame`, which meant the set was a property of the source and nobody
	// could open with a different one without editing it. Every row here is the
	// same three facts the code held - a world name, the scripts that build it,
	// and why it is worth having - so the set becomes a preference and the
	// reasoning survives as the note beside each row.
	//
	// The keys are what land in `studio.json` and they never change. A row may
	// be renamed for the interface freely; renaming its key silently unticks it
	// for everybody who had it on.
	const std::array<Editor::DefaultWorldEntry, 24> &DefaultWorldCatalogue() {
		static const std::array<Editor::DefaultWorldEntry, 24> catalogue{{
			{"rings",
			 "Rings",
			 "Rings.luau",
			 "",
			 "Orbiting rings of parts. The scene this engine has drawn since v0.1, "
			 "and the "
			 "cheapest thing on this list to open.",
			 false},
			{"meshgrid",
			 "MeshGrid",
			 "MeshGrid.luau",
			 "",
			 "Every built-in mesh on a pedestal. Seeded from the six built-in ids, "
			 "so it names "
			 "no content and issues no fetch.",
			 false},
			{"hallway",
			 "Hallway",
			 "Hallway.luau",
			 "",
			 "A lit corridor - the scene for looking at shadows and local lights "
			 "without a "
			 "skybox washing them out.",
			 false},
			{"skygrid",
			 std::string_view(SKYGRID_WORLD),
			 "SkyGrid.luau",
			 "",
			 "Sparse geometry over empty sky. Mostly background, so nothing hides a "
			 "culling or projection mistake.",
			 false},
			{"mirrors",
			 std::string_view(MIRROR_WORLD),
			 "Mirrors-1-world.luau",
			 "",
			 "A hall of mirrors: graded walls, a facing-pane corridor, a three-pane "
			 "chain and a net of triangle facets. Lays its own floor, so it wants no "
			 "baseplate.",
			 false},
			{"assets",
			 std::string_view(ASSETS_WORLD),
			 "Assets.luau",
			 "",
			 "One labelled bay for each of the six kinds of content this engine can "
			 "name, so "
			 "the frame says which pipeline broke rather than only that one did.",
			 false},
			{"slide",
			 std::string_view(SLIDE_WORLD),
			 "Slide.luau",
			 "",
			 "A physics park. Blocks down a curve and off the end ask for integrate, "
			 "broad phase, narrow phase and solver at once; welded machines, every 3D "
			 "adornment and a value-object scoreboard watch them.",
			 false},
			{"portals",
			 std::string_view(PORTAL_WORLD),
			 "Portals-1-world.luau",
			 "",
			 "Three rooms in a square building with a quarter missing, joined by one "
			 "wall-sized `Wormhole` doorway. A lap of three right turns closes, "
			 "which is where the class is a thing you can see.",
			 false},
			{"tunnels",
			 std::string_view(TUNNELS_WORLD),
			 "Tunnels.luau",
			 "",
			 "The doorway world's claim made walkable: two tunnels whose insides are "
			 "not the "
			 "length their outsides promise.",
			 false},
			{"playground",
			 std::string_view(PLAYGROUND_WORLD),
			 "Playground.luau",
			 "PlaygroundPad.luau",
			 "A morning meadow with a spiral stair, stepping stones and a beam to "
			 "climb, and half of the teleport pair: walk onto a pad and arrive in the "
			 "arena. The pad is its own script because a scene naming a destination "
			 "only works in a universe that has one.",
			 false},
			{"arena",
			 std::string_view(ARENA_WORLD),
			 "Arena.luau",
			 "ArenaPad.luau",
			 "A torchlit arena at dusk, and the other half of the teleport pair.",
			 false},
			{"teleport-lobby",
			 std::string_view(TELEPORT_LOBBY),
			 "Teleport.luau",
			 "",
			 "Teleport lobby: pads that send one player or a whole party, and a "
			 "button a client asks with. Tick both teleport rows and play with "
			 "several clients.",
			 false},
			{"teleport-arena",
			 std::string_view(TELEPORT_ARENA),
			 "Teleport.luau",
			 "",
			 "Teleport arena, where the lobby's pads lead. Lists who arrived, with "
			 "whom and from where.",
			 false},
			{"immersive-one",
			 std::string_view(IMMERSIVE_ONE),
			 "ImmersivePortals.luau",
			 "",
			 "Crossing by walking through a hole rather than by standing on a tile. "
			 "One script "
			 "in both worlds, branching on the world's own name - two files "
			 "mirroring each "
			 "other by hand drift.",
			 false},
			{"particles",
			 "Particles",
			 "Particles.luau",
			 "",
			 "A night fair: four flipbook fox bays, effect stalls, a beam and a trail "
			 "in front of a firefly emitter grid. Off by default: the grid is not "
			 "cheap.",
			 false},
			{"decals",
			 "Decals",
			 "Decals.luau",
			 "",
			 "A firing range of projected decals: bullet holes on curved and swinging "
			 "targets, scorches, footprints, a puddle and an area marker.",
			 false},
			{"effects",
			 "Effects",
			 "Effects.luau",
			 "",
			 "A quarry yard of mesh particles, with a blast, a firework and a sparking "
			 "coil that each play their parts in time.",
			 false},
			{"interface-effects",
			 "Interface Effects",
			 "InterfaceEffects.luau",
			 "",
			 "A reward screen whose motion is particles in the interface: a glittering "
			 "card, confetti, a fuse, snow, ink and a coin with a trail.",
			 false},
			{"magic",
			 "Magic",
			 "Magic.luau",
			 "",
			 "Spells fired at a snowy highland, which they dig holes in. The whole "
			 "stack from "
			 "a spell graph to a crater, through Luau modules ported from a Rojo "
			 "project without "
			 "an edit. Off by default: it builds about five thousand parts on the "
			 "first tick.",
			 false},
			{"immersive-two",
			 std::string_view(IMMERSIVE_TWO),
			 "ImmersivePortals.luau",
			 "",
			 "The far side of the pair above. Both are held awake so neither is a "
			 "frozen "
			 "picture of the other.",
			 false},
			{"wormhole-hub-meadow",
			 std::string_view(HUB_MEADOW),
			 "WormholeHub.luau",
			 "",
			 "Wormhole hub, dawn meadow: three doorways, one to each of the other "
			 "hub worlds. Tick all four to walk between them.",
			 false},
			{"wormhole-hub-dunes",
			 std::string_view(HUB_DUNES),
			 "WormholeHub.luau",
			 "",
			 "Wormhole hub, noon dunes. Every doorway shows its world live.",
			 false},
			{"wormhole-hub-lagoon",
			 std::string_view(HUB_LAGOON),
			 "WormholeHub.luau",
			 "",
			 "Wormhole hub, dusk lagoon. One script builds all four, branching on "
			 "the world's name.",
			 false},
			{"wormhole-hub-starfield",
			 std::string_view(HUB_STARFIELD),
			 "WormholeHub.luau",
			 "",
			 "Wormhole hub, night starfield. All four are held awake.",
			 false},
		}};
		return catalogue;
	}

	engine::ecs::Entity LayBaseplate(Store &store) {
		// Idempotent, so this is also how the Workspace is found.
		const engine::ecs::Entity workspace = engine::scene::InstallServices(store);

		engine::scene::PartDesc desc;
		desc.Size = engine::core::Vector3{512.0f, 1.0f, 512.0f};
		// Centred half a stud down, so the top face is the y = 0 plane that
		// a part dropped at the origin rests on.
		desc.Frame = engine::core::CFrame{engine::core::Vector3{0.0f, -0.5f, 0.0f}};
		const engine::ecs::Entity baseplate = engine::scene::MakePart(store, desc);
		if (baseplate == engine::ecs::NULL_ENTITY) return baseplate;

		store.SetInstanceName(baseplate, "Baseplate");
		// Roblox's "Dark stone grey", the colour of its Baseplate template.
		if (auto *visual = store.GetMutableImmediate<engine::scene::Visual>(baseplate)) {
			visual->Tint = engine::core::Color3::FromRGB(99, 95, 98);
		}
		store.SetParent(baseplate, workspace);
		return baseplate;
	}

	// The engine log, teed into the Output panel.
	//
	// **Without this the Output panel is a list of the editor's own
	// announcements**, and the one thing an author actually wants there - what
	// their script printed, and the error when it stopped - goes to a terminal
	// they did not open. `print`, `warn` and `error` are userland globals that
	// land in this logger, which `core/Log.hpp` says in its first sentence.
	//
	// **Thread-safe because it has to be.** A world ticks on a job worker, a
	// script's error is logged from there, and the panel is drawn on the driver
	// thread. `base_sink<std::mutex>` gives the lock; `Take` hands the lines
	// over and leaves none, so nothing is drawn twice.
	class PanelSink final : public spdlog::sinks::base_sink<std::mutex> {
	  public:
		std::vector<Message> Take() {
			std::lock_guard lock(Guard);
			std::vector<Message> taken;
			taken.swap(Pending);
			return taken;
		}

	  protected:
		void sink_it_(const spdlog::details::log_msg &message) override {
			// The payload rather than the formatted line. A panel line does not
			// want the timestamp and the logger name that a terminal does -
			// there is one process, the lines are in order, and the width is
			// worth more than the prefix.
			Message line;
			line.Text.assign(message.payload.data(), message.payload.size());

			switch (message.level) {
			case spdlog::level::err:
			case spdlog::level::critical:
				line.Level = LogLevel::Error;
				break;
			case spdlog::level::warn:
				line.Level = LogLevel::Warning;
				break;
			default:
				line.Level = LogLevel::Info;
				break;
			}

			std::lock_guard lock(Guard);

			// Bounded here as well as in the panel, because a script erroring
			// every tick at sixty ticks a second fills this between two frames
			// whatever the panel does with it afterwards.
			if (Pending.size() < 4096) {
				Pending.push_back(std::move(line));
			}
		}

		void flush_() override {}

	  private:
		std::mutex Guard;
		std::vector<Message> Pending;
	};

	const char *Describe(RunMode mode) {
		switch (mode) {
		case RunMode::Edit:
			return "Edit";
		case RunMode::Server:
			return "Run";
		case RunMode::Play:
			return "Play";
		}
		return "?";
	}

	const char *Describe(EditAuthority authority) {
		switch (authority) {
		case EditAuthority::Authoritative:
			return "server";
		case EditAuthority::ClientLocal:
			return "client - local only";
		}
		return "?";
	}

	Editor::Editor()
		: State(std::make_unique<EditorState>()), ScriptEdits(State->ScriptEdits),
		  PreviewMeshBounds(State->PreviewMeshBounds), ContentTextureFacts(State->ContentTextureFacts),
		  ContentShapes(State->ContentShapes), ImageGraphContent(State->ImageGraphContent),
		  LiveGraphs(State->LiveGraphs), Renderer(State->Renderer), Shaders(State->Shaders),
		  ShaderInspector(State->ShaderInspector), InspectedShader(State->InspectedShader),
		  EditableMeshes(State->EditableMeshes), EditableImages(State->EditableImages),
		  ImageGraphMeshes(State->ImageGraphMeshes), GameInterface(State->GameInterface),
		  ViewportImages(State->ViewportImages), UniverseFileSettings(State->UniverseFileSettings),
		  Surfaces(State->Surfaces), DrawnInstances(State->DrawnInstances),
		  ParticleFrames(State->ParticleFrames), AnimationPreviews(State->AnimationPreviews),
		  FrozenVisibleInstances(State->FrozenVisibleInstances), FreeEyes(State->FreeEyes),
		  LightPathProbes(State->LightPathProbes), PreparedWorld(State->PreparedWorld),
		  PendingUniverseOpenInfo(State->PendingUniverseOpenInfo) {
		PlayedInput = std::make_unique<PlayedInputAdapter>();
		PlayedInput->Translator.EnablePresentationInput();
		PlayedInput->Scripted.EnablePresentationInput();
		ResizeViewports(DEFAULT_EXTRA_VIEWPORTS);
	}

	Editor::~Editor() {
		Shutdown();
	}

	Editor::WorldRun::WorldRun() = default;
	Editor::WorldRun::~WorldRun() = default;
	Editor::WorldRun::WorldRun(WorldRun &&) noexcept = default;
	Editor::WorldRun &Editor::WorldRun::operator=(WorldRun &&) noexcept = default;

	void Editor::ResizeViewports(size_t extras) {
		const size_t previous = Extras.size();
		if (PortalImages && previous != extras) {
			for (size_t slot = std::min(previous, extras) + 1; slot <= previous + 1; ++slot) {
				PortalImages->RemoveViewport(slot);
			}
		}

		Extras.resize(extras);
		Viewers.resize(1 + extras);
		Overlays.resize(1 + extras);
		State->Adornments.resize(1 + extras);
		State->Probes.resize(1 + extras);
		GuiLists.resize(1 + extras);
		GuiParticles.resize(1 + extras);
		GuiRouterStoreIdentities.resize(1 + extras);
		GuiRouterRuntimeIdentities.resize(1 + extras);
		ViewportPresentations.resize(1 + extras);
		ViewportSignedBesideRows.resize(1 + extras);
		ViewportParticleVisibility.resize(1 + extras);
		GuiRouters.resize(1 + extras);
		AdornmentRouters.resize(1 + extras);
		GuiRouterWorlds.resize(1 + extras);

		// **"Viewport 2" upwards, and the main panel is "Viewport 1".** The
		// numbering is what a person reads in the View menu and what the saved
		// layout keys its dock node on, so it is derived from the index and
		// never from creation order - panel 5 is "Viewport 6" in every session
		// whether it was made first or last.
		for (size_t index = previous; index < Extras.size(); index++) {
			Extras[index].Title = "Viewport " + std::to_string(index + 2);

			// Where the main camera is. See `AddViewport`: a panel left at the
			// identity opens looking at nothing.
			Extras[index].Yaw = CameraYaw;
			Extras[index].Pitch = CameraPitch;
			Extras[index].Frame = CameraFrame;
		}
	}

	size_t Editor::AddViewport() {
		// **The main panel first, because the View menu no longer names it.**
		// Every panel in this program is closable and the menu is the only way
		// back - `mono.studio/AGENTS.md` - and with one entry standing for every
		// viewport, that entry has to be the way back to the first one too. A
		// person who shut Viewport from its title bar presses New Viewport and
		// gets it, rather than a second panel beside a hole.
		if (!ShowViewport) {
			ShowViewport = true;
			return 0;
		}

		return AddExtraViewport();
	}

	size_t Editor::AddExtraViewport() {
		for (size_t index = 0; index < Extras.size(); index++) {
			if (!Extras[index].Open) {
				Extras[index].Open = true;
				Extras[index].HiddenByViewMenu = false;
				return index + 1;
			}
		}

		ResizeViewports(Extras.size() + 1);
		Extras.back().Open = true;
		return Extras.size();
	}

	size_t Editor::AddViewportBeside(size_t index) {
		const WorldId showing = ViewportWorld(index);

		// **An extra, never the main one.** `AddViewport` hands the main panel
		// back first because the menu has to be able to reopen it - but the main
		// panel follows the active world by construction, so a `+` that returned
		// it would open a view of a different scene from the one it was pressed
		// on.
		const size_t made = AddExtraViewport();

		// **Pinned to the world the panel it came from is showing, rather than
		// left following the active one.** The button is on that panel's tab
		// strip, so "another view of this" is what pressing it means - a new
		// panel that jumped to whatever scene happened to be active would be a
		// second view of something else.
		if (ViewportState *view = ExtraAt(made); view != nullptr) {
			view->World = showing;

			// Where the panel it was opened from is looking, so the two start
			// as one picture and diverge as somebody moves. Opening at the
			// identity looks past the world and reads as a panel that does not
			// work - `Initialise` gives the same reason.
			if (const ViewportState *from = ExtraAt(index); from != nullptr) {
				view->Frame = from->Frame;
				view->Yaw = from->Yaw;
				view->Pitch = from->Pitch;
			} else {
				view->Frame = CameraFrame;
				view->Yaw = CameraYaw;
				view->Pitch = CameraPitch;
			}
			view->CameraMemory.Place(showing, ViewportCameraPose{view->Frame, view->Yaw, view->Pitch});
		}

		return made;
	}

	bool Editor::Initialise(const Options &options) {
		Settings = options;

		FocusFrameGraphFrames = Settings.FocusFrameGraph ? 4 : 0;
		IdleCloseSeconds = Settings.IdleCloseSeconds;

		// **Counted from the main panel, so `--viewports 1` is the default and
		// `--viewports 6` makes the five it does not already have.** The main
		// one is always there; only the extras are opened here.
		if (Settings.StartViewports > 1) {
			const size_t wanted = Settings.StartViewports - 1;
			if (wanted > Extras.size()) {
				ResizeViewports(wanted);
			}
			for (size_t index = 0; index < wanted; index++) {
				Extras[index].Open = true;
				Extras[index].HiddenByViewMenu = false;
			}
		}

		// Before anything reads a file. Changing it later would leave whatever
		// had already loaded pointing at the old tree.
		if (!Settings.Assets.empty()) {
			engine::core::Paths::SetAssetsOverride(Settings.Assets);
			ENGINE_INFO("assets from {}", Settings.Assets.string());
		} else {
			(void)engine::assets::OpenBundle(engine::assets::LinkedBundle());
		}

		if (!SDL_SetAppMetadata("Atomic Studio", nullptr, "io.github.spookexe.atomicgameengine.studio")) {
			ENGINE_WARN("SDL_SetAppMetadata: {}", SDL_GetError());
		}

		if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) {
			ENGINE_ERROR("SDL_Init: {}", SDL_GetError());
			return false;
		}

		StartupWindow startup;
		engine::render::StartupProgressCallback startupProgress;
		if (!Settings.Headless) {
			if (startup.Open(engine::core::Paths::Assets() / "icon.png")) {
				startupProgress = [&](const engine::render::StartupProgress &progress) {
					return startup.Update(progress.Completed, progress.Total, progress.ShaderName);
				};
			}
			Window = SDL_CreateWindow(
				"atomic studio",
				Settings.Width,
				Settings.Height,
				SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN
			);
			if (!Window) {
				ENGINE_ERROR("SDL_CreateWindow: {}", SDL_GetError());
				return false;
			}
			NativeAccessibility = std::make_unique<client::AccessibilityAdapter>(Window);

			SDL_Surface *icon = SDL_LoadPNG((engine::core::Paths::Assets() / "icon.png").string().c_str());
			if (icon == nullptr) {
				ENGINE_WARN("SDL_LoadPNG icon: {}", SDL_GetError());
			} else {
				if (!SDL_SetWindowIcon(Window, icon)) {
					ENGINE_WARN("SDL_SetWindowIcon: {}", SDL_GetError());
				}
				SDL_DestroySurface(icon);
			}
		}

		// Before the renderer, whose pipelines the pool builds side by side. The
		// configured count wins, and zero means work it out - see
		// `parallel::ConfiguredWorkers`.
		const unsigned configured = engine::parallel::ConfiguredWorkers();
		engine::parallel::Jobs::Start(configured != 0 ? configured : engine::parallel::WorkersPerHost(1));

		// Null when headless, which is what puts the renderer in that mode.
		// Plugin dock widgets paint CanvasGroups through Dear ImGui's CPU target.
		// Retaining source pixels gives that bounded path image samples without a
		// GPU readback. TextureTable caps retained copies at 256 MiB.
		if (!Renderer.Initialise(
				Window, static_cast<uint32_t>(Settings.FramesInFlight), true, 0, startupProgress
			)) {
			return false;
		}
		// Meshes and imported textures stay shared in Studio, while shaders are
		// prepared per world; views find those by world name.
		Renderer.SetShaderOwnersFollowWorlds(true);
		startup.Close();
		if (Window != nullptr && !SDL_ShowWindow(Window)) {
			ENGINE_WARN("SDL_ShowWindow: {}", SDL_GetError());
		}

		// **Said once here and applied per panel, where the world is entered.**
		// The depth belongs to the world being shown - `workspace.SurfaceBounces`
		// - or is the renderer's own when it states none, so a value
		// pushed once at startup would be taken back by the first panel that
		// draws. The log is what this line is for: a run pinning the number has
		// overridden the scene, and that is worth saying out loud.
		if (Settings.SurfaceBounces > 0) {
			ENGINE_INFO(
				"surfaces: {} bounce(s), overriding whatever the world asks for", Settings.SurfaceBounces
			);
		}

		// Immediate mode is the default. Saved ceilings control the separate
		// presentation schedule; --uncapped bypasses them for this run.
		if (!Settings.Headless && !Renderer.SetVerticalSync(false)) {
			// **The preference follows the device rather than the other way
			// round.** A driver with no immediate present mode is an ordinary
			// machine, not a fault, and the frame limiter below must not run
			// against a display that is already pacing the frame.
			ENGINE_WARN(
				"this device will not present without vblank; frames stay "
				"paced by the display"
			);
			VerticalSync = true;
		}

		engine::ui::InterfaceSettings interfaceSettings;
		interfaceSettings.Docking = true;
		interfaceSettings.PlatformWindows = true;
		interfaceSettings.DisplayWidth = Settings.Width;
		interfaceSettings.DisplayHeight = Settings.Height;

		// The layout is configuration too. Keeping it under the same root as the
		// preferences makes a second or automated Studio fully isolated instead
		// of silently reading and rewriting the live editor's dock arrangement.
		interfaceSettings.LayoutPath = studio::ConfigPath("layout.ini").string();

		// **Beside the layout, for the layout's reason.** Keys are a thing
		// somebody sets once and expects to find again; a table forgotten on
		// exit is a rebinding page that does not really rebind anything. Every
		// action ships unbound, so a fresh install reads nothing and the menus
		// are the whole interface until somebody says otherwise. See
		// `Keybinds::Load`.
		LoadConfiguration();
		State->InputProfiles =
			std::make_unique<engine::inputactions::ProfileKeeper>(studio::InputProfileFolder());
		PlayedInput->Translator.SaltDevices(State->InputProfiles->Salt());

		// **After the configuration, because the scale lives in it.** The
		// preferences page writes an interface scale and this is the only place
		// it can be read back before the fonts are rasterised at it - taking it
		// from `Options` alone was what made the slider forget itself between
		// runs. `LoadConfiguration` has already reconciled `--scale` against the
		// file; see `Options::ScaleAuthored`.
		interfaceSettings.Scale = Settings.Scale;

		// **Built here rather than lazily on the first fetch**, so a
		// misconfigured source says so at start-up in the log rather than as a
		// stream of individually plausible failures later - `ContentRoot::Mount`'s
		// rule, which every other resolver in this stack already follows.
		RebuildContentClients();

		// **The interface runs headless, and that is the point.** Its backends
		// need a window and are not started without one - but the context is, so
		// every panel's code executes, every layout is computed and every action
		// a script or an agent triggers goes through exactly the path a person's
		// click would. What is missing is the drawing.
		if (!Interface.Initialise(Renderer, Window, interfaceSettings)) {
			ENGINE_ERROR("the editor interface would not start");
			return false;
		}

		// Game widgets use the same retained renderer as a shipped client. Studio's
		// Dear ImGui interface is only the host overlay, so a rendering profile can
		// enable, disable, preview, or replace the `interface` graph node without
		// taking the editor chrome with it.
		if (!Renderer.OpenInterface(GameInterface, 16.0f * interfaceSettings.Scale)) {
			ENGINE_WARN(
				"no game interface pass; viewport ScreenGui elements will not "
				"be drawn"
			);
		}
		GameInterface.SetFontPackage(engine::ui::GuiFontPackage());
		GameInterface.SetImageSource([this](const engine::core::Name &name) {
			engine::render::InterfaceImage image;
			const engine::core::Name owner =
				GameImageOwner(name, GameInterfaceImageOwner, GameInterfaceImageFallbackOwner);
			image.Texture = Renderer.TextureHandle(name, owner);
			image.SampledSRGB = Renderer.TextureSamplesSRGB(name, owner);
			if (image.Texture == nullptr) {
				return image;
			}
			image.Cell = Renderer.TextureCell(name, AnimationSeconds, owner);
			(void)Renderer.TextureSize(name, image.Width, image.Height, owner);
			return image;
		});
		GameInterface.SetViewportSource([this](engine::ecs::Entity instance) {
			return ViewportImages.Resolve(instance);
		});

		if (!Interface.IsDrawable()) {
			ENGINE_INFO("headless: the panels run and nothing draws them");
		}

		// Attached before anything else runs, so a failure during start-up is
		// in the panel rather than only in a terminal nobody opened.
		Sink = std::make_shared<PanelSink>();
		engine::core::Log::Logger().sinks().push_back(Sink);

		// **Every class a game file can name, registered before one is read.**
		// A loader that depended on somebody else having registered `Part`
		// first would fail with "no class named Part" on a perfectly good file.
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();
		engine::script::ScriptClass();

		// **Before any world is built, which is what the header asks for.** A
		// resource is keyed by a component id too, so one registered lazily by
		// the first `SetResource` takes the compiler's spelling of the type and
		// aborts the process once the table is sealed - at a call site with
		// nothing to do with physics.
		//
		// `PreparePhysicsWorld` calls this itself, and that is exactly why it
		// cannot be the only caller: by then a world exists.
		engine::physics::RegisterPhysicsComponents();
		engine::water::RegisterWaterTypes();
		engine::game::RegisterWaterSpray();

		engine::world::UniverseSettings interactiveWorlds;
		interactiveWorlds.CatchUpShare = engine::world::INTERACTIVE_CATCH_UP_SHARE;
		Universe = std::make_unique<engine::world::Universe>(interactiveWorlds);
		(void)Universe->OnState([](WorldId, engine::ecs::Store &store, engine::world::WorldState state) {
			(void)engine::weather::SetWeatherWorldPaused(
				store,
				state == engine::world::WorldState::Suspended || state == engine::world::WorldState::Faulted
			);
		});
		if (!Universe->ConfigurePresentation(1)) {
			Say("could not configure portal image transport", LogLevel::Error);
			return false;
		}
		PortalImages = std::make_unique<engine::render::PortalImageHost>(*Universe, Renderer);
		Commands = std::make_unique<CommandLog>(*Universe);
		Team = std::make_unique<TeamCreate>(*Commands, *Universe);
		InstallHistoryWatcher();
		if (Settings.DataFactory) {
			if (!Settings.Game.empty() || !Settings.RojoProject.empty() ||
				Settings.StartIn != RunMode::Edit) {
				ENGINE_ERROR("--data-factory requires an empty Studio universe in edit mode");
				return false;
			}
			if (Settings.ControlPort < 0) {
				ENGINE_ERROR("--data-factory requires --mcp-port");
				return false;
			}
			if (!StartDataFactoryHost()) {
				return false;
			}
		}

		// After both, because several polls read them.
		RegisterOperators();

		if (Settings.DataFactory) {
			GameName = Name(DEFAULT_GAME);
			UniverseNameDraft = std::string(GameName.Text());
		} else if (!Settings.Game.empty()) {
			if (!OpenGame(Settings.Game)) {
				// Not fatal. An editor that refused to start because of one bad
				// file is an editor you cannot use to fix that file.
				NewGame();
			}
		} else {
			NewGame();
		}

		// The provider is external to an authored game, so it is applied after
		// the game has finished replacing worlds and before any script can run.
		// A broken image is reported but does not make the editor unusable.
		(void)ConfigureDataStore();

		// **After the game, because a sync builds *into* a scene.** With no game
		// named that scene is the empty one `NewGame` just made, which is the
		// case somebody pointing this at a Rojo repository wants: the project is
		// the whole content of the run.
		if (!Settings.RojoProject.empty()) {
			const std::string name = Settings.RojoProject.filename().string();
			if (name.size() > 14 && name.compare(name.size() - 14, 14, ".universe.json") == 0) {
				SyncRojoWorlds(Settings.RojoProject);
			} else {
				SyncRojo(Settings.RojoProject);
			}
		}

		// **After the game, so the demo is a world added to whatever opened.**
		// A name nothing answers to is reported and the run carries on, which
		// is the menu's behaviour for a demo whose file went missing.
		if (!Settings.Demo.empty()) {
			const engine::examples::DemosLoader demos;
			std::optional<engine::examples::DemoEntry> demo =
				demos.Find(engine::examples::DemoKind::Script, Settings.Demo);
			if (!demo) {
				demo = demos.Find(engine::examples::DemoKind::World, Settings.Demo);
			}
			if (!demo || !AddExampleWorld(*demo)) {
				ENGINE_WARN("--demo: no bundled demo called '{}'", Settings.Demo);
			}
		}

		// **The scene a capture was asked for, made the active one.** The
		// capture photographs whichever world the drawing viewport shows, so
		// naming one has to move the viewport rather than reach past it - there
		// is one scene target per panel and only the panel that drew this frame
		// has anything in it.
		//
		// Done here, before the first frame, so every frame of the run is of the
		// scene under test rather than only the captured one. A name nothing
		// answers to is ignored: a capture is a diagnostic, and one that aborted
		// a run because a scene had been renamed would be worse than one that
		// photographs the default.
		if (!Settings.AssetPipelineStart.empty())
			OpenAssetPipeline(Settings.AssetPipelineStart, Settings.AssetPipelineBake);

		// Team Create from the command line, once worlds exist to share.
		if (!Settings.TeamName.empty())
			std::snprintf(TeamNameField, sizeof(TeamNameField), "%s", Settings.TeamName.c_str());
		if (Settings.TeamHost >= 0) {
			TeamPortField = Settings.TeamHost;
			HostTeam();
			ENGINE_INFO("team create: {}", TeamStatus);
		} else if (!Settings.TeamJoin.empty()) {
			if (const auto address = engine::net::Endpoint::Parse(Settings.TeamJoin)) {
				JoinTeam(*address, false);
			} else {
				TeamStatus = "not an address: " + Settings.TeamJoin;
			}
			ENGINE_INFO("team create: {}", TeamStatus);
		}

		if (!Settings.CaptureWorld.empty()) {
			const WorldId wanted = Universe->Find(Name(Settings.CaptureWorld));
			if (wanted.IsValid()) {
				Active = wanted;
				SelectionWorld = Active;
			}
			// A name that is missing here may be a client that Play has yet to make.
			// The frame that asks for the picture looks again, and warns.
		}

		// Back and up, looking at the origin - where a new scene's first part
		// is. A camera at the origin looking down the axis starts inside
		// whatever gets made first, which reads as a black viewport.
		const ViewportCameraPose initialCamera = DefaultViewportCamera();
		CameraYaw = initialCamera.Yaw;
		CameraPitch = initialCamera.Pitch;
		CameraFrame = initialCamera.Frame;
		if (!Settings.CameraStart.empty()) {
			float x = 0.0f, y = 0.0f, z = 0.0f;
			if (std::sscanf(Settings.CameraStart.c_str(), "%f,%f,%f", &x, &y, &z) == 3) {
				CameraFrame = engine::core::CFrame::LookAt({x, y, z}, engine::core::Vector3::Zero);
				const engine::core::Vector3 angles = CameraFrame.ToAngles();
				CameraPitch = angles.X;
				CameraYaw = angles.Y;
				if (!Settings.Demo.empty())
					DemoCameraPose = ViewportCameraPose{CameraFrame, CameraYaw, CameraPitch};
				// **An asked-for pose is not reframed.** The startup worlds are
				// queued to frame whatever they build first (`FrameWorldContents`),
				// which keeps a pose's direction but moves the eye to fit that
				// content, so a capture of a plugin's scene would come out at one
				// distance whatever `--camera` says.
				PendingFrame.clear();
			}
		}

		// **Every extra viewport starts where the main one does.** Left at the
		// identity it sits at the origin looking down an axis, which is inside
		// or past whatever the world holds - a panel that opens showing nothing
		// reads as a panel that does not work, and that is exactly how it read.
		//
		// This is the pass for the panels that already exist; `ResizeViewports`
		// does the same for any made later, which is why the camera is placed
		// just above rather than just below.
		for (ViewportState &view : Extras) {
			view.Yaw = CameraYaw;
			view.Pitch = CameraPitch;
			view.Frame = CameraFrame;
		}

		// After the game is loaded and the camera is placed, because starting a
		// run needs worlds to start it in.
		// **Every world, because a command line means the game and not a
		// scene.** `--run play` is how a build server and a capture drive the
		// editor; there is no focused viewport to scope it to, and starting one
		// scene would leave the others silent in a check that means to exercise
		// all of them. A person picks a scene; a flag takes the lot.
		PlayClients = std::clamp(Settings.PlayClients, 1, MAXIMUM_COMMAND_LINE_PLAY_CLIENTS);
		// The saved preference as well as `--decoupled-display`: the
		// preference already set `DecoupledDisplay`, and the renderer has to be
		// told or the setting reads on while frames still wait for the display.
		if ((Settings.DecoupledDisplay || DecoupledDisplay) && !Settings.Headless)
			DecoupledDisplay = Renderer.SetDecoupledDisplay(true);
		if (Settings.StartIn != RunMode::Edit) {
			for (const WorldId id : Universe->Worlds()) {
				// One that is running already came with the demo it is a part of.
				if (!Universe->IsRemote(id) && !IsRunning(id)) {
					SetRunMode(id, Settings.StartIn);
				}
			}
			if (WorldImportActive) DemoRunMode = Settings.StartIn;
		}

		// **After the game is loaded**, so the first thing a client can ask
		// about is a universe that has its worlds rather than an empty one.
		if (!StartControl() && Settings.DataFactory) return false;
		if (Settings.DashboardPort >= 0)
			State->Web.Start({
				.Port = static_cast<uint16_t>(Settings.DashboardPort),
				.Program = "studio",
				.Unit = "frame",
				.BudgetMilliseconds = 1000.0f / 60.0f,
			});
		if (Settings.DeviceBridgePort >= 0) {
			std::string failure;
			if (PlayedInput->Devices.Start(
					{static_cast<uint16_t>(Settings.DeviceBridgePort), Settings.DeviceBridgeToken}, failure
				))
				Say("devices: listening on 127.0.0.1:" + std::to_string(PlayedInput->Devices.Port()) +
					", token in " + PlayedInput->Devices.TokenFile().string());
			else
				Say("devices: " + failure, LogLevel::Error);
		}

		// **After the universe exists and before the first frame**, because a
		// plugin holds a `Store &` and there has to be one. Reloaded whenever
		// the active world is replaced - see `OpenGame` - for the same reason:
		// a runtime outliving the world it was started against is a reference
		// into a store that has gone.
		LoadPlugins();
		// After the plugins, whose widgets are panels too.
		if (Settings.ShowEveryPanel) SetEveryPanel(true);

		Running = true;
		return true;
	}

	void Editor::Shutdown() {
		if (ShutdownInProgress) return;
		Running = false;
		if (WorldLifecycleBlocked()) {
			ShutdownPending = true;
			return;
		}
		RetireAllGuiInput();
		ShutdownPending = false;
		if (FrameGraphState.Sampler) engine::core::FrameGraph::SetSink({});
		PendingRuns.clear();
		ReadyRuns.clear();
		struct ShutdownScope {
			bool &Active;
			explicit ShutdownScope(bool &active) : Active(active) {
				Active = true;
			}
			~ShutdownScope() {
				Active = false;
			}
		} shutdown(ShutdownInProgress);
		struct PluginShutdownScope {
			bool &Reloading;
			bool Previous;
			explicit PluginShutdownScope(bool &reloading) : Reloading(reloading), Previous(reloading) {
				Reloading = true;
			}
			~PluginShutdownScope() {
				Reloading = Previous;
			}
		} pluginShutdown(PluginReloadInProgress);
		WeatherAudio_.reset();
		ReleaseProceduralPreview();
		ReleaseImageComposerPreview();
		ImageComposer.reset();
		// A prepared import owns no universe state, but its result fields belong
		// to this editor and must outlive the task writing them.
		if (State->WorldImport) State->WorldImport->Cancelled.store(true, std::memory_order_relaxed);
		State->WorldImport.reset();
		State->RobloxImport = std::make_unique<RobloxImportJob>();
		State->Vegetation.Plant.Stop();
		State->Planets.End();
		WorldImportActive = false;
		if (State->CellWait) State->CellWait->Cancelled.store(true, std::memory_order_relaxed);
		State->CellWait.reset();
		State->ThumbnailWork.reset();
		State->Imports.Cancel();

		// **First, and before the universe goes.** A socket thread parked on a
		// request the frame loop will never pump again would keep the process
		// alive; Stop wakes it and joins.
		ControlServer.Stop();
		PlayedInput->Devices.Stop();
		State->Web.Stop();
		// Product rows capture editor and renderer services, so their guards must
		// drain while those services still exist.
		StudioInputControlHook.Close();
		StudioSceneRenderingHook.Close();
		StudioControlHook.Close();
		PermanentControlHooks.clear();

		// **Before anything is torn down**, because the graph's history is what
		// is being written and a snapshot taken after the universe has gone is
		// a snapshot of the shutdown.
		if (!Settings.ProfileSnapshot.empty()) {
			if (engine::core::FrameGraph::WriteSnapshot(Settings.ProfileSnapshot)) {
				ENGINE_INFO("frame graph written to {}", Settings.ProfileSnapshot.string());
			} else {
				ENGINE_ERROR("could not write {}", Settings.ProfileSnapshot.string());
			}
		}

		if (!Settings.ProfileFolded.empty()) {
			if (engine::core::FrameGraph::WriteFolded(Settings.ProfileFolded)) {
				ENGINE_INFO(
					"folded frame graph written to {} ({} frames)",
					Settings.ProfileFolded.string(),
					engine::core::FrameGraph::FoldedFrames()
				);
			} else {
				ENGINE_ERROR("could not write {}", Settings.ProfileFolded.string());
			}
		}

		// Beside it, and for the same reason: the tag tree describes what the
		// editor was holding, and a report written after teardown describes an
		// empty one.
		if (!Settings.HeapReport.empty()) {
			const engine::core::HeapTotals heap = engine::core::HeapProfile::Totals();
			const engine::render::GpuMemoryStatistics gpu = Renderer.MemoryStatistics();
			ENGINE_INFO(
				"heap: {:.1f} MiB live in {} block(s), {:.1f} MiB peak, {} tag(s)",
				static_cast<double>(heap.LiveBytes) / (1024.0 * 1024.0),
				heap.LiveBlocks,
				static_cast<double>(heap.PeakBytes) / (1024.0 * 1024.0),
				heap.Nodes
			);
			ENGINE_INFO(
				"gpu heap: {:.1f} MiB logical live, {:.1f} MiB peak",
				static_cast<double>(gpu.LiveBytes) / (1024.0 * 1024.0),
				static_cast<double>(gpu.PeakBytes) / (1024.0 * 1024.0)
			);
			if (engine::core::HeapProfile::WriteReport(Settings.HeapReport) &&
				Renderer.AppendMemoryReport(Settings.HeapReport)) {
				ENGINE_INFO("heap report written to {}", Settings.HeapReport.string());
			} else {
				ENGINE_ERROR("could not write {}", Settings.HeapReport.string());
			}
		}

		SaveConfiguration();
		(void)FlushDataStore();

		// Runtimes hold a `Store &`, and the stores are the universe's. Let go
		// of every one of them before it goes away.
		EndAllRuns();
		Runs.clear();
		StopAllPlaytestPlugins();
		StudioPluginBindings.OnChanged({});
		Plugins.clear();
		UnloadPlugins(ScriptPlugins);
		StopCppPlugins(CppPlugins);

		// Its leases capture the factory session and its session borrows the
		// universe, so release both before the universe disappears.
		FactoryHost.reset();

		// Takes its destroy observer back while the stores are still there.
		ScriptEdits.Release(Universe.get());
		// Before the universe, because it holds a reference to it.
		Commands.reset();
		PortalImages.reset();
		Universe.reset();

		// Detached before the sink is dropped. The logger is process-wide and
		// outlives this object; a sink left on it after the editor is gone is a
		// dangling entry the next log line walks into.
		if (Sink != nullptr) {
			auto &sinks = engine::core::Log::Logger().sinks();
			sinks.erase(std::remove(sinks.begin(), sinks.end(), Sink), sinks.end());
			Sink.reset();
		}

		client::FinishScreenshots();
		engine::parallel::Jobs::Stop();

		// Interface before renderer: the imgui backend releases GPU objects the
		// device made, so a device destroyed first leaves them to be freed by
		// nothing.
		GameInterface.Shutdown();
		Interface.Shutdown();
		const auto retiredPreviewTextures = RetiredProceduralPreviewTextures;
		for (const engine::core::Name texture : retiredPreviewTextures)
			ReleaseRetiredProceduralPreviewTexture(texture);
		// Retiring an old texture can unblock release of the current preview.
		const auto remainingPreviewTextures = RetiredProceduralPreviewTextures;
		for (const engine::core::Name texture : remainingPreviewTextures)
			ReleaseRetiredProceduralPreviewTexture(texture);
		Renderer.Shutdown();
		// After the renderer, which writes them.
		State->Screenshots.Clear();
		PlayedInput->Rumble.Stop();
		for (SDL_Gamepad *gamepad : PlayedInput->Gamepads)
			SDL_CloseGamepad(gamepad);
		PlayedInput->Gamepads.clear();
		for (SDL_Joystick *joystick : PlayedInput->Joysticks)
			SDL_CloseJoystick(joystick);
		PlayedInput->Joysticks.clear();

		NativeAccessibility.reset();
		if (Window != nullptr) {
			SDL_DestroyWindow(Window);
			Window = nullptr;
		}

		SDL_Quit();
	}

	void Editor::SampleLoopRates() {
		const double now = engine::core::Clock::Seconds();
		if (Rates.WindowStart == 0.0) Rates.WindowStart = now;
		const double elapsed = now - Rates.WindowStart;
		if (elapsed < 0.5) return;
		Rates.LoopHz = static_cast<float>(Rates.Loops / elapsed);
		Rates.PresentHz = static_cast<float>(Rates.Presents / elapsed);
		Rates.Loops = Rates.Presents = 0;
		Rates.WindowStart = now;
	}

	int Editor::Run() {
		using LoopClock = engine::render::PresentationSchedule::Clock;
		// When the universe next owes a tick, so the loop sleeps until then
		// rather than polling for it. Empty while no world ticks.
		std::optional<LoopClock::time_point> tickDue;
		// How long `Present` takes, as a slowly falling peak, so an image due
		// just before a tick waits for it (`ImageWaitsForTick`).
		std::chrono::nanoseconds imageCost{};
		int result = 0;
		while (Running) {
			// **Acquisition comes first, and that is the whole of the input-latency
			// fix.** `Renderer::Render` blocks the better part of a frame waiting
			// for the display, and it used to do so *after* the events had been
			// read - so every frame was built from input that was already a frame
			// old, and no amount of speed between the two would have closed it.
			// The editor was measured at 0.8 ms of CPU work in a 16.67 ms frame:
			// the delay was never the work, it was where the sleeping happened.
			//
			// **The frame is opened before the wait rather than after it**, and
			// that is what puts the wait on the graph. `WaitForFrame` blocks on
			// the display and used to sit outside every span, so the largest
			// single thing an editor does with vertical sync on was invisible -
			// the panel reported a two-millisecond frame while the wall clock
			// said sixteen, and the difference had nowhere to be. `Idle` is the
			// honest category for it, which is what lets the panel keep leading
			// with busy time while the graph still accounts for the whole frame.
			engine::core::FrameGraph::BeginFrame();
			{
				ENGINE_PROFILE_CAT("Application", engine::core::ProfileCategory::Engine);

				bool presentationDue = false;
				{
					ENGINE_PROFILE_CAT("frame schedule", engine::core::ProfileCategory::Engine);

					const float ceiling = ScheduledRate();
					const uint32_t presentationRate =
						ceiling > 0.0f ? static_cast<uint32_t>(std::lround(ceiling)) : 0u;
					if (Presentations.Rate() != presentationRate) {
						Presentations.SetRate(presentationRate);
					}
					presentationDue = Presentations.Due(engine::render::PresentationSchedule::Clock::now());
				}

				std::optional<SDL_Event> waitedEvent;
				const bool decoupledDisplay = DecoupledDisplay && !Settings.Headless;
				if (presentationDue && decoupledDisplay && DisplayPollMissed && FactoryHost == nullptr) {
					// Due, but the last poll found the display busy: yield for a
					// millisecond rather than spin, then poll again.
					ENGINE_PROFILE_CAT("display poll wait", engine::core::ProfileCategory::Idle);
					SDL_Event event;
					if (SDL_WaitEventTimeout(&event, 1)) waitedEvent = event;
				} else if (!Settings.Headless && FactoryHost == nullptr) {
					const auto deadlines = [&] {
						const LoopClock::time_point now = LoopClock::now();
						LoopDeadlines next;
						next.UntilImage = Presentations.Remaining(now);
						if (tickDue.has_value()) next.UntilTick = *tickDue - now;
						// Images paced by the display, or uncapped, never wait for a tick.
						if (Presentations.Rate() > 0) next.ImageCost = imageCost;
						return next;
					};
					const Sint32 milliseconds =
						LoopWaitMilliseconds(deadlines(), MAXIMUM_EVENT_WAIT_MILLISECONDS);
					if (milliseconds > 0) {
						// SDL removes the event it wakes for. Keep it and give it to
						// PumpEvents first, before it drains events queued after it.
						ENGINE_PROFILE_CAT("event wait", engine::core::ProfileCategory::Idle);
						SDL_Event event;
						if (SDL_WaitEventTimeout(&event, milliseconds)) {
							waitedEvent = event;
						}
					}
					// Asked again after the wait, so an image whose deadline the
					// wait reached goes out this turn rather than the next. Woken
					// by input before the tick an image waits for, the turn
					// handles the input and the image stays due.
					presentationDue = Presentations.Due(LoopClock::now()) && !ImageWaitsForTick(deadlines());
				}

				bool renderingActive = false;
				if (presentationDue) {
					ENGINE_PROFILE_CAT("frame deadline", engine::core::ProfileCategory::Idle);

					// A frame that could not be acquired is minimised, mid-resize, or
					// still owned by the GPU in immediate mode.
					// The result gates presentation below, after simulation,
					// control, collaboration, and plugins have continued, so an
					// invisible editor allocates and submits no rendering work.
					//
					// Immediate mode waits for the next available image too. Polling here
					// acquired and cancelled a command buffer on every miss, repeated the
					// whole editor update, and cut one-frame-in-flight throughput instead
					// of increasing it.
					if (decoupledDisplay) {
						renderingActive = Renderer.PollForFrame();
						DisplayPollMissed = !renderingActive;
					} else {
						renderingActive = Renderer.WaitForFrame();
					}
				}

				float delta = 0.0f;
				LoopClock::time_point deltaMeasured;
				{
					ENGINE_PROFILE_CAT("frame clock", engine::core::ProfileCategory::Engine);
					delta = Clock.Tick();
					deltaMeasured = LoopClock::now();
					PresentationDeltaSeconds += delta;
				}

				PumpEvents(waitedEvent ? &*waitedEvent : nullptr);
				DriveScriptInput();
				if (Universe != nullptr)
					PlayedInput->Devices.Serve(
						*Universe, PlayedInput->AutomatedWorld, engine::core::Clock::Seconds()
					);

				// **Between input and simulation**, which is where a person's click
				// would have landed. A tool that starts a world or writes a property
				// is doing what a hand on the mouse does, so it happens at the same
				// point in the frame and needs no separate ordering story.
				PumpControl();
				ControlWantsProfile = ControlSurface.WantsProfiling();

				// Beside the control surface, and idle unless somebody has opened
				// the panel: `TeamCreate` holds no socket until it is asked to look.
				if (Team != nullptr) {
					// **Named, because a pump that is not on the graph is
					// indistinguishable from a stall.** It holds no socket until
					// somebody opens the panel, so on most frames this span is the
					// null check and nothing else - which is a useful thing for the
					// graph to say out loud.
					ENGINE_PROFILE_CAT("team create", engine::core::ProfileCategory::Network);
					const double now = engine::core::Clock::Seconds();
					Team->Pump(now);
					NoticeTeamTest();
					if (EditStream *stream = Team->Edits(); stream != nullptr && now >= TeamPresenceAt) {
						RemotePresence presence;
						presence.DisplayName = TeamNameField[0] == '\0' ? "Studio" : TeamNameField;
						const WorldId world = ViewportWorld(FocusedViewport);
						presence.World = world.IsValid() ? Universe->NameOf(world).Text() : std::string();
						const ViewportState *view = ExtraAt(FocusedViewport);
						presence.Position = view != nullptr ? view->Frame.Position : CameraFrame.Position;
						if (world.IsValid() && !Selection.empty()) {
							Universe->Enter(world, [&](Store &store) {
								presence.Selection = PathOf(store, Selection.front());
							});
						}
						stream->PublishPresence(presence, now);
						TeamPresenceAt = now + 0.1;
					}
				}

				// **Beside the control surface and for its reason**, which the
				// comment above already gives: a plugin writing a property is doing
				// what a hand on the mouse does, so it happens where a click would
				// have landed rather than needing an ordering story of its own.
				//
				// Before `Simulate`, so a plugin that moved something sees the
				// physics of the frame it moved it in.
				PumpPlugins(delta);

				Simulate(delta);
				// Counted from when `delta` was read, because the worlds'
				// accumulators hold frame time up to that moment; counting from
				// now would make every tick late by this frame's work.
				tickDue.reset();
				if (Advancing) {
					const double seconds = Universe->SecondsUntilNextTick();
					if (std::isfinite(seconds)) {
						tickDue = deltaMeasured + std::chrono::duration_cast<std::chrono::nanoseconds>(
													  std::chrono::duration<double>(seconds)
												  );
					}
				}
				++Rates.Loops;
				SampleLoopRates();
				PumpVideos(delta);
				PumpWeatherAudio();
				PumpSounds();
				if (engine::core::Clock::Seconds() >= NextDataStoreFlush) {
					(void)FlushDataStore();
					NextDataStoreFlush = engine::core::Clock::Seconds() + 1.0;
				}
				// A decoupled loop presents only a claimed frame: presenting
				// without one would make `Render` wait for the display.
				if (renderingActive ||
					(presentationDue && !decoupledDisplay && Interface.HasPlatformWindows())) {
					const LoopClock::time_point presentStarted = LoopClock::now();
					Present(PresentationDeltaSeconds);
					imageCost = std::max<std::chrono::nanoseconds>(
						LoopClock::now() - presentStarted, imageCost - imageCost / 16
					);
					++Rates.Presents;
					PresentationDeltaSeconds = 0.0f;
					Presentations.Consume(engine::render::PresentationSchedule::Clock::now());
				}

				// Last in the application span, so the heap is sampled after the
				// frame released its transient renderer storage while the cost of
				// reading CPU and GPU memory still belongs to this cycle.
				{
					ENGINE_PROFILE_CAT("memory sample", engine::core::ProfileCategory::Engine);
					SampleFrameRows();
					SampleHeaps();
					SampleMemoryGraphs();
					if (State->Web.Due()) SampleDashboard();
				}

				{
					ENGINE_PROFILE_CAT("frame limit", engine::core::ProfileCategory::Engine);
					if (Settings.MaximumFrames >= 0 && FramesDrawn >= Settings.MaximumFrames) {
						Running = false;
					}
				}
			}

			engine::core::FrameGraph::EndFrame();

			if (!engine::render::DeviceLossOf(Renderer).empty()) {
				CloseAfterDeviceLoss();
				result = 1;
			}
		}

		if (ShutdownPending) Shutdown();
		return result;
	}

	// The SDL event kinds worth telling apart in a frame graph.
	//
	// **A switch and not a table, because SDL exposes no name API**, and every
	// string is a literal with static storage because
	// `ENGINE_PROFILE_DYNAMIC_STABLE` keeps the pointer rather than copying.
	// `mono.client` carries the same list for the same reason; two copies of a
	// switch over an enum somebody else owns is cheaper than a shared header
	// between a `client`-tier program and this one.
	static std::string_view EventName(uint32_t type) {
		switch (type) {
		case SDL_EVENT_QUIT:
			return "quit";
		case SDL_EVENT_KEY_DOWN:
			return "key down";
		case SDL_EVENT_KEY_UP:
			return "key up";
		case SDL_EVENT_TEXT_INPUT:
			return "text input";
		case SDL_EVENT_MOUSE_MOTION:
			return "mouse motion";
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			return "mouse down";
		case SDL_EVENT_MOUSE_BUTTON_UP:
			return "mouse up";
		case SDL_EVENT_MOUSE_WHEEL:
			return "mouse wheel";
		case SDL_EVENT_WINDOW_RESIZED:
			return "window resized";
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			return "window pixel size";
		case SDL_EVENT_WINDOW_MINIMIZED:
		case SDL_EVENT_WINDOW_MAXIMIZED:
		case SDL_EVENT_WINDOW_RESTORED:
			return "window state";
		case SDL_EVENT_WINDOW_FOCUS_GAINED:
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			return "window focus";
		case SDL_EVENT_DROP_FILE:
		case SDL_EVENT_DROP_TEXT:
			return "drop";
		default:
			return "other event";
		}
	}

	void Editor::PumpEvents(const SDL_Event *first) {
		ENGINE_PROFILE("pump events");
		PlayedInput->Translator.BeginFrame();

		// **The clock read once per pump rather than once per event.** Every
		// input kind below set `LastInputSeconds` from `Clock::Seconds()`, and a
		// mouse dragged across the window delivers a motion event per position
		// the pointer was sampled at - which is dozens a frame, each paying a
		// clock read to record the same instant. Nothing reads this value at a
		// resolution finer than a frame: it decides whether the editor may drop
		// to its idle rate, and "did anything happen this frame" is the whole
		// question.
		bool sawInput = false;

		{
			ENGINE_PROFILE("poll events");

			auto process = [this, &sawInput](const SDL_Event &event) {
				if (event.type == SDL_EVENT_JOYSTICK_ADDED) {
					if (SDL_IsGamepad(event.jdevice.which)) {
						if (SDL_Gamepad *gamepad = SDL_OpenGamepad(event.jdevice.which); gamepad != nullptr) {
							PlayedInput->Gamepads.push_back(gamepad);
							SDL_Event mapped = event;
							mapped.type = SDL_EVENT_GAMEPAD_ADDED;
							mapped.gdevice.which = event.jdevice.which;
							PlayedInput->Translator.HandleEvent(mapped);
						}
					} else if (SDL_Joystick *joystick = SDL_OpenJoystick(event.jdevice.which);
							   joystick != nullptr) {
						PlayedInput->Joysticks.push_back(joystick);
					}
				}
				if (event.type == SDL_EVENT_JOYSTICK_REMOVED) {
					std::erase_if(PlayedInput->Gamepads, [&event](SDL_Gamepad *gamepad) {
						if (SDL_GetGamepadID(gamepad) != event.jdevice.which) return false;
						SDL_CloseGamepad(gamepad);
						return true;
					});
					std::erase_if(PlayedInput->Joysticks, [&event](SDL_Joystick *joystick) {
						if (SDL_GetJoystickID(joystick) != event.jdevice.which) return false;
						SDL_CloseJoystick(joystick);
						return true;
					});
				}
				// **A span per event kind**, because a pump that is slow says
				// nothing about why: a window resize is a synchronous round trip to
				// the window system and a keystroke is not, and one bar covering
				// both cannot tell them apart.
				ENGINE_PROFILE_DYNAMIC_STABLE(
					"event", EventName(event.type), engine::core::ProfileCategory::Engine
				);

				// **Every event, before anything else looks at it.** imgui decides
				// whether it wanted an event after being told about it, so a
				// program that filtered first would have a script editor that never
				// received the letter W because the camera was listening for it.
				Interface.ProcessEvent(event);
				PlayedInput->Translator.HandleEvent(event);

				if (PendingControlClick.has_value() && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
					event.button.windowID == (Window == nullptr ? 0 : SDL_GetWindowID(Window)) &&
					event.button.button == PendingControlClick->Button &&
					event.button.x == PendingControlClick->X && event.button.y == PendingControlClick->Y) {
					PendingControlClick->DownProcessed = true;
				}
				if (PendingControlKey.has_value() && event.type == SDL_EVENT_KEY_DOWN &&
					event.key.windowID == (Window == nullptr ? 0 : SDL_GetWindowID(Window)) &&
					static_cast<uint32_t>(event.key.scancode) == PendingControlKey->Scancode &&
					static_cast<uint32_t>(event.key.key) == PendingControlKey->Key) {
					PendingControlKey->DownProcessed = true;
				}
				if (PendingControlText.has_value() && event.type == SDL_EVENT_TEXT_INPUT &&
					event.text.windowID == (Window == nullptr ? 0 : SDL_GetWindowID(Window)) &&
					event.text.text == PendingControlText->Text.c_str()) {
					PendingControlText->Processed = true;
				}

				if (event.type == SDL_EVENT_QUIT) {
					if (Settings.Headless)
						Running = false;
					else
						QuitRequested = true;
				}

				// **What "idle" means, decided here rather than asked of imgui.**
				// `ImGuiIO::WantCaptureMouse` answers whether the *interface* wanted
				// an event, which is false for every frame somebody spends flying
				// the viewport - and a camera being flown is the last moment to drop
				// to the idle frame rate. Any input at all resets the clock.
				switch (event.type) {
				case SDL_EVENT_MOUSE_MOTION:
				case SDL_EVENT_MOUSE_BUTTON_DOWN:
				case SDL_EVENT_MOUSE_BUTTON_UP:
				case SDL_EVENT_MOUSE_WHEEL:
				case SDL_EVENT_KEY_DOWN:
				case SDL_EVENT_KEY_UP:
				case SDL_EVENT_TEXT_INPUT:
				case SDL_EVENT_DROP_FILE:
				case SDL_EVENT_WINDOW_RESIZED:
				case SDL_EVENT_WINDOW_FOCUS_GAINED:
					sawInput = true;
					break;
				default:
					break;
				}

				// **One event per dropped path, which is what makes multi-select
				// drag and drop free.** SDL brackets a multi-file drop with
				// `DROP_BEGIN` and `DROP_COMPLETE` and sends a `DROP_FILE` for each
				// path between them, so importing each as it arrives handles one
				// file, forty files and a folder without a special case for any of
				// them.
				//
				// **Not filtered by whether imgui wanted the event.** A drop has no
				// keyboard or mouse capture to respect - imgui does not consume
				// them - and a drop that only worked when the pointer was over the
				// right panel would be a rule nobody could guess.
				if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr) {
					DropAssetPath(event.drop.data);
				}
				if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
					event.window.windowID == SDL_GetWindowID(Window)) {
					QuitRequested = true;
				}
			};

			if (first != nullptr) {
				process(*first);
			}

			SDL_Event event;
			const auto poll = [&event] {
				ENGINE_PROFILE("SDL event queue");
				return SDL_PollEvent(&event);
			};
			while (poll()) {
				process(event);
			}
		}

		// Once, from the flag the loop set. See `sawInput`.
		if (sawInput) {
			LastInputSeconds = engine::core::Clock::Seconds();
		}

		// **A signal stops the editor without the unsaved-changes prompt.** It
		// comes from a terminal or a process manager, with nobody at the window
		// to answer, and a prompt nobody answers is an editor that ignores
		// `kill`. See `studio/Termination.hpp`. Studio has no autosave, so the
		// log says when work is discarded.
		if (const int signal = TakeTerminationSignal(); signal != 0) {
			if (HasUnsavedChanges())
				ENGINE_WARN(
					"{}: closing without saving; unsaved changes are discarded", TerminationSignalName(signal)
				);
			else
				ENGINE_INFO("{}: closing", TerminationSignalName(signal));
			QuitRequested = false;
			Running = false;
		}
	}

	void Editor::PreviewEditAnimations(float frameSeconds) {
		ENGINE_PROFILE_CAT("edit animation preview", engine::core::ProfileCategory::Animation);
		// **Only a copy of the tracks' clock, never the world's or the rows'.**
		// An edited world does not tick (see `Simulate`), so a plugin previewing
		// a clip would otherwise hold its first pose for ever. The preview lives
		// in `AnimationPreviews` rather than the store, so a save, autosave,
		// Play snapshot, undo step or the modified flag never sees it; the pose
		// is sampled from it at presentation (`PresentWithAnimationPreview`).
		// Running worlds and replicas advance their rows on their tick.
		if (Universe == nullptr) return;
		std::unordered_set<Name> previewed;
		for (const WorldId world : Universe->Worlds()) {
			if (IsRunning(world) || IsReplicaWorld(world) || Universe->IsRemote(world)) continue;
			const Name name = Universe->NameOf(world);
			if (FactoryHost != nullptr && FactoryHost->Session()->OwnsWorld(name.Text())) continue;
			auto &tracks = AnimationPreviews[name];
			Universe->Enter(world, [&](Store &store) {
				std::erase_if(tracks, [&](const auto &entry) {
					return !store.Alive(entry.first) ||
						   store.Get<engine::scene::AnimationTrack>(entry.first) == nullptr;
				});
				store.Each<const engine::scene::AnimationTrack>(
					[&](Entity entity, const engine::scene::AnimationTrack &authored) {
						auto [found, added] = tracks.try_emplace(entity, PreviewedTrack{authored, authored});
						PreviewedTrack &entry = found->second;
						if (!added && std::memcmp(&entry.Authored, &authored, sizeof(authored)) != 0)
							entry = PreviewedTrack{authored, authored};
						entry.Preview = engine::scene::AdvancedAnimationTrack(entry.Preview, frameSeconds);
					}
				);
			});
			if (tracks.empty()) {
				AnimationPreviews.erase(name);
			} else {
				previewed.insert(name);
			}
		}
		// A world that started running, closed or was renamed keeps no preview.
		std::erase_if(AnimationPreviews, [&](const auto &entry) { return !previewed.contains(entry.first); });
	}

	void Editor::PresentWithAnimationPreview(
		std::span<const WorldId> worlds, const std::function<void()> &present
	) {
		// **Installed around the present and removed after it**, so the preview
		// exists only while presentation samples, skins and collects it. The
		// pose lands in the resource rather than in `Bone` rows, so no row moves
		// and no listener hears a change. See `scene::AnimationPreview`.
		std::vector<WorldId> installed;
		for (const WorldId world : worlds) {
			if (Universe == nullptr || !world.IsValid() || Universe->IsRemote(world) || IsRunning(world))
				continue;
			const auto found = AnimationPreviews.find(Universe->NameOf(world));
			if (found == AnimationPreviews.end()) continue;
			Universe->Enter(world, [&](Store &store) {
				engine::scene::AnimationPreview preview;
				for (const auto &[entity, track] : found->second)
					preview.Tracks.emplace(entity, track.Preview);
				store.SetResource(std::move(preview));
			});
			installed.push_back(world);
		}
		present();
		for (const WorldId world : installed)
			Universe->Enter(world, [](Store &store) {
				store.RemoveResource<engine::scene::AnimationPreview>();
			});
	}

	void Editor::Simulate(float frameSeconds) {
		Renderer.PumpCompute();
		ENGINE_PROFILE_CAT("simulation", engine::core::ProfileCategory::Simulation);

		// **Cleared first and set once, at the tick.** Every early return below
		// is a frame the universe does not advance, and `Present` has to know
		// which - see `studio::PresentationAlpha` for what reading it wrong
		// did.
		Advancing = false;

		if (FactoryHost != nullptr) FactoryHost->Session()->RunDeferredRequests();

		PreviewEditAnimations(frameSeconds);

		if (!AnyRunning() && FactoryHost == nullptr) {
			// **A world being edited does not tick, and that is deliberate.**
			// A universe that simulated while somebody was authoring would
			// settle physics under their hands - a part placed in the air would
			// be on the floor by the time they looked away, and nothing would
			// tell them why.
			//
			// Nothing running means nothing ticks at all; the worlds that *are*
			// running are kept apart from the ones that are not by
			// `SyncWorldStates`, which suspends the rest.
			return;
		}

		// **Paused when every running scene is paused.** `Universe::Tick`
		// advances the universe rather than a world, so a half-paused universe
		// is expressed by suspending the paused worlds - which is what the loop
		// below does - rather than by skipping the tick.
		bool anyLive = false;
		const auto effectivelyPaused = [this](const WorldRun &run) {
			if (run.Paused) return true;
			return FactoryHost != nullptr &&
				   FactoryHost->Session()->AllSystemsPaused(Universe->NameOf(run.World).Text());
		};
		{
			ENGINE_PROFILE_CAT("world states", engine::core::ProfileCategory::Simulation);
			SyncWorldStates();
			for (const WorldRun &run : Runs)
				if (!effectivelyPaused(run)) anyLive = true;
			if (FactoryHost != nullptr) {
				for (const WorldId world : Universe->Worlds()) {
					if (FactoryHost->Session()->OwnsWorld(Universe->NameOf(world).Text()) &&
						Universe->StateOf(world) == engine::world::WorldState::Active)
						anyLive = true;
				}
			}
		}

		ActivePlayLinks.clear();
		for (WorldRun &run : Runs) {
			if (!effectivelyPaused(run)) continue;
			for (const auto &link : run.Links)
				if (link) ActivePlayLinks.push_back(link.get());
		}
		// A paused world still settles what was on its way, as the frame's other
		// clocks still run.
		for (PlayLink *link : ActivePlayLinks)
			link->AdvanceNetwork(frameSeconds);
		(void)PlayLink::FlushPausedMany(*Universe, ActivePlayLinks);
		for (WorldRun &run : Runs) {
			if (!effectivelyPaused(run)) continue;
			Universe->Enter(run.World, [](engine::ecs::Store &store) {
				if (const auto *publication = store.Resource<engine::scene::WeatherClockPublication>();
					publication && publication->Pending) {
					auto acknowledged = *publication;
					acknowledged.Pending = false;
					store.SetResource(acknowledged);
				}
			});
		}
		if (!anyLive) {
			// **The clock stops and nothing else does.** The runtimes are
			// still alive, their connections still exist and the snapshot Stop
			// restores is untouched - a paused run resumes rather than
			// restarts. Skipping the tick is the whole of it, which is why
			// this is a flag and not a fourth `RunMode`.
			return;
		}

		// **Before the tick, so a world woken this frame ticks this frame.**
		// Opening a world and then not running it until the next frame is a
		// teleport that arrives one frame late for no reason anybody could
		// find.
		{
			ENGINE_PROFILE_CAT("world lifecycle", engine::core::ProfileCategory::Simulation);
			UpdateWorldLifecycle();
		}

		// **Every world, together.** `Universe::Tick` runs them under the
		// universe's `ExecutionMode`, which is `WorldParallel` by default - so
		// subworlds are already simulated alongside each other rather than one
		// after another, and suspending the empty ones is what keeps that
		// affordable.
		// **Before the tick, not after it - and a server publishes after.** The
		// difference is the editor, and it cost a failing test to find.
		//
		// A world clears its change bits at the *start* of a tick, so bits set
		// during the tick's own phases survive until the next one begins.
		// `mono.server` therefore publishes straight after ticking and loses
		// nothing, because on a server every write happens inside a system.
		//
		// **In a studio they do not.** Dragging a part in the viewport, typing a
		// number into the properties panel, deleting an instance - every one of
		// those is a write between two ticks, and a publish that ran before them
		// and a `ClearChanges` that ran after would drop the bit without anyone
		// being told. The author would watch the server view move and the client
		// view sit still, which reads as replication being broken rather than as
		// an ordering mistake.
		//
		// Publishing here catches both: the previous tick's system writes are
		// still marked, and so is everything done to the world since. The tick
		// below then clears exactly what was just sent.
		{
			ENGINE_PROFILE_CAT("replication links", engine::core::ProfileCategory::Network);
			// **A Play authority that no panel shows draws no cloth, soft
			// bodies or strands, as a server never does.** Its client steps and
			// draws its own copies, so the authority's meshes were only sent
			// over the link and written over in the replica, which then rebuilt
			// its cloth: in ClothBench the links took 20 ms a frame and under 1
			// without. A panel showing the authority brings them back next tick.
			std::vector<WorldId> shownWorlds;
			for (size_t panel = 0; panel <= Extras.size(); ++panel)
				if (ViewportOpen(panel)) shownWorlds.push_back(ViewportWorld(panel));
			for (const WorldRun &run : Runs)
				for (const std::unique_ptr<PlayLink> &link : run.Links) {
					if (link == nullptr) continue;
					const WorldId authority = link->AuthorityWorld();
					const bool withheld = std::ranges::find(shownWorlds, authority) == shownWorlds.end();
					Universe->Enter(authority, [withheld](const Store &store) {
						engine::deform::WithholdPresentation(store, withheld);
					});
				}
			// A panel on the server looks through the editor's own camera, which its world
			// knows nothing of. Plants stand round that camera, and none are grown for a
			// server no panel shows. The surf of a long coast goes along with it too.
			for (const WorldRun &run : Runs) {
				if (Universe->IsRemote(run.World)) continue;
				engine::vegetation::VegetationOnlookers onlookers;
				for (size_t panel = 0; panel <= Extras.size(); ++panel)
					if (ViewportOpen(panel) && ViewportWorld(panel) == run.World)
						onlookers.Eyes.push_back(
							(panel == 0 ? CameraFrame : Extras[panel - 1].Frame).Position
						);
				Universe->Enter(run.World, [&](Store &store) {
					engine::water::SetShoreOnlookers(store, onlookers.Eyes);
					engine::vegetation::SetVegetationOnlookers(store, std::move(onlookers));
				});
			}
			ActivePlayLinks.clear();
			for (WorldRun &run : Runs) {
				if (effectivelyPaused(run)) {
					continue;
				}
				for (const std::unique_ptr<PlayLink> &link : run.Links) {
					if (link != nullptr) {
						link->AdvanceNetwork(frameSeconds);
						ActivePlayLinks.push_back(link.get());
					}
				}
			}
			PlayLink::StepMany(
				*Universe, ActivePlayLinks, [this](WorldId world) -> engine::script::Runtime * {
					const WorldRun *run = RunOf(world);
					return run != nullptr ? run->Runtime.get() : nullptr;
				}
			);
		}

		Advancing = true;
		Universe->Tick(frameSeconds);
		// Camera arms that left last frame through a mouth into another world
		// are cast there now, between ticks, for this frame's camera to read.
		client::ServeWormholeFarCasts(*Universe);

		// **After the tick, because a teleport is applied at the barrier.** A
		// script's `TeleportService:Teleport` destroys the player in this world
		// immediately and the destination rebuilds them when the driver delivers
		// - which is inside `Universe::Tick`. Looking before it would see the
		// player gone and the arrival not yet made, and this would drop a client
		// that was mid-flight.
		{
			ENGINE_PROFILE_CAT("follow teleports", engine::core::ProfileCategory::Simulation);
			FollowTeleports();
		}
	}

	void Editor::Present(float frameSeconds) {
		ENGINE_PROFILE_CAT("presentation", engine::core::ProfileCategory::Render);

		// **Before the panels draw, so the numbers they show are this frame's.**
		// Sampling afterwards would put the frame-rate history one frame behind
		// the graph it is drawn beside.
		{
			ENGINE_PROFILE_CAT("sample frame", engine::core::ProfileCategory::Render);
			SampleFrame(frameSeconds);
		}

		// Drained once per frame, before anything draws it. The sink collects
		// from whatever thread logged; this is the only place the panel's own
		// list is written, which is what keeps the panel free of a lock.
		if (Sink != nullptr) {
			ENGINE_PROFILE_CAT("output", engine::core::ProfileCategory::Engine);
			for (Message &line : Sink->Take()) {
				line.Serial = NextOutputSerial++;
				Output.push_back(std::move(line));
			}
			while (Output.size() > OUTPUT_LIMIT) {
				Output.pop_front();
			}
		}

		// The interface first, because the viewport rectangle it produces is
		// what the world is projected for - and a frame that drew the world
		// against last frame's rectangle would stretch for one frame after
		// every splitter drag.
		//
		// **Profiled, and it was not.** Building the panels is most of an
		// editor's frame - every window, every table, every widget's layout -
		// and it had no span at all, so it appeared in the frame graph as a wide
		// blank between the simulation and `Renderer::Render`. The panel was
		// telling the truth twice over and neither reading was legible: the gap
		// *was* the interface, and `unmarked` was already counting it. A hole in
		// a flame graph reads as a broken widget, which is exactly how it was
		// reported.
		// **Before the interface, so a panel drawn this frame reads this
		// frame's numbers.** Pumping after would show the counters as they were
		// a frame ago, which for a rate row is the difference between a
		// transfer that looks stalled and one that is.
		//
		// Cheap when nothing is configured: both are absent and this is two
		// null checks.
		{
			ENGINE_PROFILE_CAT("content", engine::core::ProfileCategory::Assets);
			PumpContent(frameSeconds);

			// Beside the other pumps and bounded the same way. Cheap when
			// nothing is configured - one null check - and safe every frame,
			// because `discord::Link` sends only what changed and only as often
			// as the protocol allows.
			PumpDiscord(engine::core::Clock::Seconds());

			// **After the panels drew and before they draw again**, which is
			// what makes "only rows imgui actually drew" the bound: a row asks
			// for a picture while drawing, and this builds a couple of them in
			// the gap. See Thumbnails.cpp.
			{
				ENGINE_PROFILE_CAT("thumbnails", engine::core::ProfileCategory::Assets);
				PumpThumbnails();
			}
		}

		const std::array<engine::core::Name, 2> retiredPreviewTextures = RetiredProceduralPreviewTextures;
		{
			ENGINE_PROFILE_CAT("build interface", engine::core::ProfileCategory::Render);

			Interface.Begin(frameSeconds);
			if (!ShutdownPending) DrawInterface();
			Interface.End();
		}

		if (ShutdownPending) return;
		{
			// **The whole of the second half of the frame, which had no span at
			// all.** `PresentWorld` picks a panel, gathers its portals and
			// surfaces, uploads whatever a script changed, presents the world
			// and then calls `Renderer::Render` - and only the last of those was
			// named. Everything before it read as a gap between "build
			// interface" and "Renderer::render", which is exactly the shape a
			// missing span has and exactly how it was reported.
			ENGINE_PROFILE_CAT("present world", engine::core::ProfileCategory::Render);
			PresentWorld(frameSeconds);
		}
		{
			ENGINE_PROFILE_CAT("present platform windows", engine::core::ProfileCategory::Render);
			Interface.PresentPlatformWindows();
		}
		// Both the main and platform-window draw data have finished using the image.
		for (const engine::core::Name texture : retiredPreviewTextures)
			ReleaseRetiredProceduralPreviewTexture(texture);

		FinishControlAutomationFrame();
	}

	void Editor::InstallExampleScript(Store &store, std::string_view file, std::string_view instanceName) {
		// **A `Script` in the tree, not a scene built behind somebody's back.**
		// `examples::LoadScene` would run the file right now and leave the
		// mirror's parts in the world as though an author had placed them -
		// which is the wrong shape for an editor twice over: the geometry would
		// be saved into every game file made from a new place, and the thing
		// that produced it would be invisible. A script instance is content: it
		// is in the explorer, it opens in the script editor, Play runs it and
		// Stop takes its work away again.
		const Entity service = store.FindFirstRoot("ServerScriptService");
		if (service == NULL_ENTITY) {
			return;
		}

		// **Located with `DemosLoader` and filed under a relative name**, and
		// the two are different on purpose. The scenes stage into
		// `<stage>/assets/examples` while `Paths::Assets()` is each program's
		// own directory - a layout mismatch `DemosLoader` already knows how to
		// bridge - so finding the file needs its fallback. What goes *into* the
		// world is the short name, because an absolute path from this machine
		// would be written into the save file.
		const engine::examples::DemosLoader demos;
		const std::filesystem::path found = demos.Resolve(engine::examples::DemoKind::Script, file);
		const Name PATH("examples/" + found.parent_path().filename().string() + "/" + std::string(file));
		const Name located(found.string());

		// **Read now and filed into the world**, rather than left as a path for
		// the runtime to resolve later. `ReadSource` looks in the cache before
		// the filesystem, so filing it here is what makes the game *contain*
		// the program - a `.agame` saved from a new place carries the text and
		// opens on a machine that has no engine checkout beside it.
		std::string text;
		std::string error;
		if (!engine::script::ReadSource(store, located, text, error)) {
			// Not fatal, and not silent. A build with no staged assets is a
			// real situation - the editor still works, it just has nothing to
			// put in the new place.
			ENGINE_WARN("no example script to install: {}", error);
			return;
		}

		engine::script::SourceCache cache;
		if (const auto *existing = store.Resource<engine::script::SourceCache>(); existing != nullptr) {
			cache = *existing;
		}
		cache.Set(PATH, text);
		store.SetResource(cache);

		const Entity script = store.CreateInstance(engine::script::ScriptClass(), std::string(instanceName));
		if (script == NULL_ENTITY) {
			return;
		}

		store.SetParent(script, service);
		store.SetProperty(script, Name("Source"), &PATH, sizeof(PATH));

		// **And the scene's own modules under it**, which is what makes an
		// example that requires them openable here at all. `examples::LoadScene`
		// does this on the way past and the editor does not go through it - it
		// installs a `Script` instance in a world it built itself - so a scene
		// whose first line is `require(script.MagicCore)` ran correctly under
		// `client --script` and failed in the one program it is authored in.
		//
		// Under the script rather than in `ReplicatedStorage`, which is the
		// whole of `MountSceneLibraries`: a world that never opens `Magic.luau`
		// has no trace of `MagicCore` in it, and a brand-new game's tree is
		// empty rather than carrying a demo's modules.
		(void)engine::examples::MountSceneLibraries(store, script, file);
		(void)engine::examples::SetDemoAttributes(store, script);
		(void)engine::examples::MountDemoCamera(store, Label(located));
	}

	bool Editor::AddExampleWorld(const engine::examples::DemoEntry &demo) {
		ENGINE_PROFILE_CAT("add demo", engine::core::ProfileCategory::Assets);
		if (demo.Kind == engine::examples::DemoKind::World) {
			return ImportWorldFile(demo.Path);
		}

		const std::string_view file = demo.Name;
		// The stem, because "StressMirrors" is a scene and "StressMirrors.luau"
		// is a file. What goes into the world is still the full name - see the
		// `InstallExampleScript` call below - so nothing downstream has to guess
		// the extension back.
		std::string stem(file);
		if (const size_t dot = stem.rfind('.'); dot != std::string::npos && dot > 0) {
			stem.erase(dot);
		}

		const auto taken = [this](const std::string &candidate) {
			const Name wanted(candidate);
			for (const WorldId id : Universe->Worlds()) {
				if (Universe->NameOf(id) == wanted) {
					return true;
				}
			}
			return false;
		};

		// **Suffixed rather than refused when the name is taken.** Somebody
		// asking for a second copy of a scene is asking for a second world, and
		// `Universe::Create` answers `NameTaken` rather than picking for them -
		// which as an error message reads as the menu being broken. This is the
		// rule `ImportUniverseFile` already applies to an imported world.
		//
		// A demo of several worlds is refused instead: its script finds its place
		// and the way to the next world by these names, so a suffix breaks both.
		std::vector<std::string> names = demo.Worlds;
		if (const auto held = std::find_if(names.begin(), names.end(), taken); held != names.end()) {
			Say(std::string(file) + " needs the name '" + *held + "', and a world has it");
			return false;
		}
		if (names.empty()) {
			std::string name = stem;
			for (int suffix = 2; suffix < 1000 && taken(name); suffix++) {
				name = stem + " " + std::to_string(suffix);
			}
			names.push_back(std::move(name));
		}

		WorldId first;
		for (const std::string &name : names) {
			const WorldId created = AddWorld(Name(name));
			if (!created.IsValid()) {
				return false;
			}
			if (!first.IsValid()) {
				first = created;
			}

			// **A script in the tree rather than a scene built here**, for the whole
			// of `InstallExampleScript`'s reason: the world is empty until Play runs
			// the script, and Stop takes its work away again. That matters more for
			// these than for the template's, because the scenes a person reaches for
			// through this menu are the ones that build a hundred thousand parts -
			// running one at edit time would put all of them in the save file.
			ENGINE_PROFILE_CAT("install demo script", engine::core::ProfileCategory::Script);
			Universe->Enter(created, [this, file, &stem](Store &store) {
				InstallExampleScript(store, file, stem + "Scene");
			});

			// **Framed once the script has built something** - see
			// `FrameWorldContents` for the scene that made this necessary. Queued
			// rather than done here, because right now the world holds one `Script`
			// and no geometry at all.
			PendingFrame.push_back(created);
			Say("added world '" + name + "' from " + std::string(file));
		}

		Active = first;
		SelectionWorld = first;
		ClearSelection();
		return true;
	}

	void Editor::ExpandWorldTree(WorldId world) {
		WorldTree &tree = TreeFor(world);
		tree.Open.clear();

		Universe->Enter(world, [&tree](Store &store) {
			// Every entity, not only the ones with children. A leaf in the open
			// set is one entry the compile never finds a child for and never
			// asks about again; filtering them out here would mean walking the
			// children of everything, which is the work the explorer is about
			// to do anyway.
			store.EachEntity([&tree](Entity instance) { tree.Open.push_back(instance); });
		});

		ExpandedWorlds.push_back(world.Index);
	}

	void Editor::ReleaseViewerCamera(size_t viewport) {
		if (PortalImages) {
			PortalImages->RemoveViewport(viewport);
		}
		if (viewport >= Viewers.size()) {
			return;
		}

		ViewerCamera &viewer = Viewers[viewport];
		if (viewer.Instance == NULL_ENTITY) {
			viewer.World = WorldId{};
			return;
		}

		// **Cleared before the destroy rather than after**, so a world that has
		// already gone - closed, or never valid - still leaves the record empty.
		// Leaving the handle behind would make the next `Ensure` believe it
		// already has a camera in a world that cannot produce one.
		const WorldId world = viewer.World;
		const Entity instance = viewer.Instance;
		const bool temporary = viewer.Temporary;
		viewer = ViewerCamera{};
		if (!temporary) return;

		if (!world.IsValid() || Universe->IsRemote(world)) {
			return;
		}

		Universe->Enter(world, [&](Store &store) {
			if (!store.Alive(instance)) {
				return;
			}

			// Restore the world camera before destroying a borrowed eye.
			if (const auto *active = store.Resource<engine::scene::ActiveCamera>();
				active != nullptr && active->Entity == instance) {
				auto restored = *active;
				restored.Entity = engine::scene::WorldCameraOf(store);
				store.SetResource(restored);
			}

			store.DestroyInstance(instance);
		});
	}

	void Editor::EnsureViewerCamera(
		size_t viewport,
		WorldId world,
		const engine::core::CFrame &eye,
		const engine::scene::Camera &lens,
		Entity follow,
		bool temporary
	) {
		if (viewport >= Viewers.size()) {
			return;
		}

		if (!world.IsValid() || Universe->IsRemote(world)) {
			ReleaseViewerCamera(viewport);
			return;
		}

		// A borrowed cross-world presentation eye belongs to its panel.
		if (Viewers[viewport].World != world || Viewers[viewport].Temporary != temporary) {
			ReleaseViewerCamera(viewport);
		}

		Universe->Enter(world, [&](Store &store) {
			const Entity workspace = engine::scene::WorkspaceOf(store);
			if (workspace == NULL_ENTITY) {
				return;
			}

			ViewerCamera &viewer = Viewers[viewport];

			// A world can drop it without this editor knowing - a snapshot
			// restore replaces every entity, and the handle this held names a
			// row that is no longer there.
			if (viewer.Instance != NULL_ENTITY && !store.Alive(viewer.Instance)) {
				viewer = ViewerCamera{};
			}

			if (viewer.Instance == NULL_ENTITY) {
				const Entity camera =
					temporary ? store.CreatePredictedInstance(engine::scene::CameraClass(), "Camera")
							  : engine::scene::EnsureWorldCamera(store);
				if (camera == NULL_ENTITY) {
					return;
				}
				if (temporary) {
					store.Set(camera, engine::scene::TransientComponent{});
					store.Set(camera, engine::ecs::ClientLocal{});
				}

				viewer.World = world;
				viewer.Instance = camera;
				viewer.Temporary = temporary;
			}
			if (!temporary && store.ParentOf(viewer.Instance) != workspace)
				store.SetParent(viewer.Instance, workspace);

			// **Named every frame, not once at creation.** It used to be set
			// only when the instance was minted, so a script assigning
			// `workspace.CurrentCamera` took the world's eye away for good - and
			// `scene::AimSurfaceCameras` reflects through whatever this names,
			// so every mirror in the scene started reflecting from a camera the
			// viewport was not looking through, with nothing on screen to say
			// why.
			engine::scene::ActiveCamera active;
			active.Entity = viewer.Instance;
			store.SetResource(active);

			// Only a temporary eye can be driven by Studio navigation. The world
			// camera's transform is authored content and must survive inspection.
			if (!temporary || follow == viewer.Instance) {
				return;
			}

			// Read first: mutable access marks the row changed even when the eye is
			// unchanged.
			const auto *current = store.Get<engine::scene::Transform>(viewer.Instance);
			const bool cameraMoved = current == nullptr || current->Frame.Position != eye.Position ||
									 current->Frame.QuaternionX != eye.QuaternionX ||
									 current->Frame.QuaternionY != eye.QuaternionY ||
									 current->Frame.QuaternionZ != eye.QuaternionZ ||
									 current->Frame.QuaternionW != eye.QuaternionW;
			if (cameraMoved) {
				if (auto *transform = store.GetMutable<engine::scene::Transform>(viewer.Instance)) {
					transform->Frame = eye;
				}
			}

			// The world camera's lens is authored state. Only a borrowed eye
			// needs the lens supplied by another world's viewport.
			if (temporary) {
				const auto *currentLens = store.Get<engine::scene::Camera>(viewer.Instance);
				if (currentLens == nullptr || !engine::scene::SameLens(*currentLens, lens))
					store.Set(viewer.Instance, lens);
			}
		});
	}

	void Editor::SampleFrame(float frameSeconds) {
		// **Sampled every frame, whether or not a panel is open.** A frame-rate
		// panel that started collecting when it was opened would show an empty
		// graph for its first second - which is exactly the second somebody
		// opened it to look at, because they opened it when the editor
		// stuttered.
		Statistics.Record(Clock.Now(), frameSeconds);

		// **Accumulated from the frame delta, and handed to the renderer that
		// draws against it.** `Renderer::SetAnimationTime` carries why the clock
		// is the caller's: a module holding one has a notion of "now" to drift.
		//
		// **Unless a fixed step was asked for**, in which case the measured delta
		// is ignored outright rather than blended with. A capture run is compared
		// against another capture run, and a clock that is *mostly* reproducible
		// produces a diff nobody can attribute - see `Options::FixedAnimationStep`.
		// A paused run keeps the image it had at the pause boundary. Advancing the
		// shared texture clock here would invalidate its scene cache even though
		// the world, camera and authored objects have not changed.
		const bool allRunsPaused =
			!Runs.empty() &&
			std::all_of(Runs.begin(), Runs.end(), [](const WorldRun &run) { return run.Paused; });
		if (!allRunsPaused)
			AnimationSeconds +=
				Settings.FixedAnimationStep > 0.0 ? Settings.FixedAnimationStep : frameSeconds;
		Renderer.SetAnimationTime(AnimationSeconds);

		// **The frame graph is only collected while it is being read live.**
		// Recording every span of every frame costs real time, and the whole
		// reason to look at that panel is that time is scarce. The client's
		// overlay makes the same trade.
		// A paused panel owns its snapshot and does not need new recordings.
		//
		// A snapshot at the end of the run counts as reading it, and is the
		// only way to profile something - a window drag - that occupies the
		// hands that would otherwise be opening the panel.
		// **Three reasons to record, and the third is not a panel.** This line
		// runs every frame and is the authority, so a caller that switched the
		// graph on from outside had it switched off again before the next frame -
		// which is exactly what `profile_frame` did until it had a flag of its
		// own to set.
		engine::core::FrameGraph::SetEnabled(
			frame_graph_detail::ShouldRecordFrameGraph(
				FrameGraphVisible,
				FrameGraphState.Paused,
				ShowScriptProfile || ShowScripting || ShowPhysicsSolver || ShowNetwork ||
					ControlWantsProfile || State->Web.IsRunning() || !Settings.ProfileSnapshot.empty() ||
					!Settings.ProfileFolded.empty()
			)
		);
		// Once, because turning folding on clears what it has accumulated.
		if (!Settings.ProfileFolded.empty() && !engine::core::FrameGraph::IsFolding()) {
			engine::core::FrameGraph::SetFoldingEnabled(true);
		}

		// The source profiler is opt-in at the VM boundary. It uses Luau's step
		// callback while visible, so enabling it anywhere else would make an
		// ordinary game tick pay for a panel nobody is reading.
		SampleScripts(ShowScriptProfile);

		// **Not turned off with the panel when a report was asked for.** Closing
		// F5 mid-run would otherwise throw away the window the report is fitted
		// over, and the panel is the natural thing to close once you have seen
		// the shape you were looking for.
		engine::core::HeapProfile::SetSamplingEnabled(
			(HeapVisible && HeapEnabled && HeapPrecise) || FrameGraphVisible || GpuFrameGraphVisible ||
			State->Web.IsRunning() || !Settings.HeapReport.empty()
		);

		// **The GPU frame graph records only while its panel is drawn (open and
		// not a hidden dock tab), enabled and not paused.** Off, the renderer writes no timestamps at all.
		// The pipeline profile panel's own timing choice raises that while the panel is on screen, and
		// the render pipeline editor keeps full timing for its pass times.
		// The page of `--dashboard` reads it as long as it runs.
		const bool gpuGraph = State->Web.IsRunning() ||
							  (GpuFrameGraphVisible && GpuFrameGraphEnabled && !GpuFrameGraphState.Paused);
		engine::core::GpuFrameGraph::SetEnabled(gpuGraph);
		engine::core::GpuFrameGraph::SetPrecise(GpuFrameGraphPrecise);
		if (State->GpuGraphWants.Next(gpuGraph, GpuFrameGraphPrecise, FocusedViewport))
			VisualResourceRevision++;

		// **GPU traffic records only while its panel is drawn**, and one editor
		// frame is one traffic frame: what the renderer moved since the last
		// call closes here. Pausing the panel holds its reading, not this.
		engine::core::GpuTraffic::SetEnabled(GpuTrafficVisible || State->Web.IsRunning());
		engine::core::GpuTraffic::EndFrame();
		State->Updates.WantedByGraph = FrameGraphVisible || GpuFrameGraphVisible || State->Web.IsRunning();
		CountUpdates(State->Updates);
		const engine::render::ProfilingTier others =
			gpuGraph || ShowRenderPipeline			? engine::render::ProfilingTier::Full
			: engine::core::FrameGraph::IsEnabled() ? engine::render::ProfilingTier::Cpu
													: engine::render::ProfilingTier::Off;
		Renderer.SetProfiling(std::max(others, State->PipelineProfile.Wanted()));
	}

	void Editor::PresentPortalDestinations(WorldId shown) {
		if (!shown.IsValid() || Universe == nullptr) {
			return;
		}

		// Gathered inside the store and acted on outside it, which is the rule
		// every cross-world step in this file keeps: `Universe::Enter` is not
		// re-entrant and presenting a world enters it.
		//
		// **By name, because that is what a wormhole mouth carries.** A destination
		// world is named rather than handled for the reason `TeleportService`
		// names one: a handle out of another world is the thing rule 3 exists to
		// refuse, and a name is resolved against the universe by whoever holds
		// both - which is this class and nothing below it.
		std::vector<Name> wanted;

		const auto want = [&wanted](Name world) {
			if (world.IsValid() && std::find(wanted.begin(), wanted.end(), world) == wanted.end())
				wanted.push_back(world);
		};
		Universe->Enter(shown, [&want](Store &store) {
			// A cross-world wormhole mouth's far cube comes from the world it names.
			store.Each<const engine::scene::Wormhole>(
				[&want](engine::ecs::Entity, const engine::scene::Wormhole &mouth) {
					want(mouth.DestinationWorld);
				}
			);
		});

		if (wanted.empty()) {
			return;
		}

		// **Resolved through the survey rather than by comparing names**: a
		// replica is registered as `"<world> (client 1)"` while the pane in it
		// still names `"<world>"`, so a straight name comparison presented
		// nothing and the attach that follows read a draw list nobody had built
		// this frame. See `client::SurveyWorlds`.
		//
		// Outside every `Enter`, because it enters worlds - the same rule the
		// gather above follows and for the same reason, and after the early
		// return because it walks the whole universe to answer.
		static thread_local std::vector<client::WorldIdentity> surveyed;
		(void)client::SurveyWorlds(*Universe, surveyed);

		std::vector<engine::world::Presentation> demand;
		demand.reserve(wanted.size());
		for (const Name &name : wanted) {
			const WorldId candidate = client::ResolveDestinationWorld(surveyed, shown, name);
			if (!candidate.IsValid()) {
				continue;
			}

			// **The same alpha rule as the panel's own world**, which is
			// `PresentationAlpha`'s whole subject: a world nothing is
			// advancing has no next tick to interpolate towards, and asking
			// for its accumulator draws every part at its birthplace.
			demand.push_back(
				engine::world::Presentation{
					candidate,
					State->PresentedTime.Take(candidate),
					PresentationAlpha(Advancing, Universe->StateOf(candidate), Universe->AlphaOf(candidate)),
				}
			);
		}

		// Wormhole destinations are independent worlds. Preparing them as one
		// joined batch keeps each on its own lane while the GPU owner consumes
		// their copied draw lists later in PresentWorld.
		std::vector<WorldId> destinations;
		for (const engine::world::Presentation &request : demand)
			destinations.push_back(request.World);
		PresentWithAnimationPreview(destinations, [&] { (void)Universe->PresentMany(demand); });
		if (!destinations.empty()) (void)RefreshLiveImageGraphs(destinations);
	}

	float Editor::DisplayRefreshHz() const {
		const SDL_DisplayID display = Window != nullptr ? SDL_GetDisplayForWindow(Window) : 0;
		const SDL_DisplayMode *mode = display != 0 ? SDL_GetCurrentDisplayMode(display) : nullptr;
		return mode != nullptr && mode->refresh_rate > 0.0f ? mode->refresh_rate : 60.0f;
	}

	float Editor::PacingCeiling() const {
		const bool focused = Interface.HasFocus();
		const bool inputIdle = engine::core::Clock::Seconds() - LastInputSeconds > IDLE_AFTER_SECONDS;
		return PresentationCeiling(
			PresentationRates{
				InterfaceActiveHz,
				InterfaceIdleHz,
				RendererFocusedHz,
				RendererUnfocusedHz,
				Settings.Uncapped || Uncapped,
			},
			focused,
			AnyRunning(),
			inputIdle
		);
	}

	float Editor::ScheduledRate() const {
		// A headless frame is diagnostic work rather than an image shown to a
		// person. It has no swapchain to pace it and bounded runs must finish
		// as quickly as the renderer can produce their requested frames. With
		// vertical sync on, the display owns the deadline instead.
		const bool decoupled = DecoupledDisplay && !Settings.Headless;
		return ScheduledPresentationRate(
			DisplayPacing{
				Settings.Headless,
				VerticalSync,
				decoupled,
				decoupled && LatestFrame && Renderer.PresentsLatestFrame(),
				DisplayRateHz > 0.0f ? DisplayRateHz : DisplayRefreshHz(),
			},
			PacingCeiling()
		);
	}

	void Editor::GatherOpenPanels() {
		Candidates.clear();

		if (ShowViewport && WorldTarget.IsValid()) {
			Candidates.push_back(0);
		}
		for (size_t index = 0; index < Extras.size(); index++) {
			const bool waits = std::exchange(Extras[index].FirstPictureWaits, false);
			if (!waits && Extras[index].Open && Extras[index].Target.IsValid()) {
				Candidates.push_back(index + 1);
			}
		}
	}

	void Editor::PresentWorld(float frameSeconds) {
		// The scheduler chooses a slot once, then hands that immutable identity to
		// the presentation path. Window focus only affects input routing, never
		// which target or camera a render call owns.
		State->PresentedTime.Begin(frameSeconds);
		GatherOpenPanels();

		if (!PreviewWanted.empty() || ProceduralPreviewWanted || MaterialPreviewWanted ||
			State->Vegetation.PictureWanted || State->Strands.PictureWanted || State->Biomes.PictureWanted) {
			Candidates.push_back(PreviewSlot());
		}

		// **A closed panel gives its camera back, every frame rather than on an
		// event.** There is no close callback to hang this on - a panel is open
		// because imgui says its window is, and it can be shut by the title bar,
		// by a menu item or by a saved layout arriving from disk. Reconciling
		// against the list that was just built covers all three, and costs a
		// walk of the panel list on a frame where nothing changed.
		//
		// Without it a session that has opened and closed panels leaves a camera
		// in the world for each one: undriven, listed in the explorer, saved
		// nowhere but visible everywhere, and one of them still named the
		// world's active camera.
		for (size_t index = 0; index < Viewers.size(); index++) {
			const bool live = index == 0 ? ShowViewport : Extras[index - 1].Open;
			if (!live) {
				ReleaseViewerCamera(index);
			}
			const bool shown = std::find(Candidates.begin(), Candidates.end(), index) != Candidates.end();
			if (!State->PanelImages.IsIdle(index, shown, ImGui::GetTime())) continue;
			const bool eyeGave = engine::render::ReleaseSceneImages(Renderer, RightEyeSlot(index));
			if (!engine::render::ReleaseSceneImages(Renderer, index) || !eyeGave) continue;
			State->PanelImages.Gave(index);
			// Nothing of its last picture is left to add to.
			ViewportPresentations[index].Reset();
			ViewportParticleVisibility[index] = {};
		}

		CollectScreenshot();
		if (ScreenshotViewport.has_value() &&
			std::find(Candidates.begin(), Candidates.end(), *ScreenshotViewport) == Candidates.end()) {
			ScreenshotViewport.reset();
			Say("screenshot skipped: that viewport is not drawing", LogLevel::Warning);
		}

		size_t viewport = 0;
		if (ScreenshotViewport.has_value() && !PendingSceneCaptureViewport.has_value()) {
			viewport = *ScreenshotViewport;
		} else if (PendingSceneCaptureViewport.has_value() &&
				   std::find(Candidates.begin(), Candidates.end(), *PendingSceneCaptureViewport) !=
					   Candidates.end()) {
			viewport = *PendingSceneCaptureViewport;
		} else if (Candidates.empty()) {
			viewport = 0;
		} else if (GuiRedrawViewport &&
				   (!GuiRedrawServed ||
					(GuiDragging.Instance != NULL_ENTITY && GuiDragging.Viewport == *GuiRedrawViewport)) &&
				   std::find(Candidates.begin(), Candidates.end(), *GuiRedrawViewport) != Candidates.end()) {
			// At most every other frame, so a GUI that changes every frame under
			// the mouse cannot starve the other panels. A held GUI drag is the
			// exception: the element follows the cursor, so its panel draws every
			// frame until the release and the others wait.
			viewport = *GuiRedrawViewport;
			GuiRedrawServed = true;
		} else {
			RoundRobin = (RoundRobin + 1) % Candidates.size();
			viewport = Candidates[RoundRobin];
			GuiRedrawServed = false;
		}
		GuiRedrawViewport.reset();

		PrepareControlScreenshot();

		if (viewport == PreviewSlot()) {
			// A preview may wear the graphs of a world that no panel shows.
			(void)RefreshLiveImageGraphs(Universe->Worlds());
			if (ProceduralPreviewWanted && RenderProceduralPreviewSlot()) return;
			if (MaterialPreviewWanted && RenderMaterialPreviewSlot()) return;
			if (RenderVegetationPreviewSlot()) return;
			if (RenderStrandPreviewSlot()) return;
			if (RenderBiomePreviewSlot()) return;
			if (RenderPreviewSlot()) {
				PreviewWanted.clear();
				return;
			}

			// It asked and could not be drawn - an unloaded mesh, or a bounds
			// entry that has gone. Fall through to the first viewport rather than
			// spending the frame on nothing.
			PreviewWanted.clear();
			viewport = Candidates.size() > 1 ? Candidates[0] : 0;
		}

		PresentViewport(viewport, frameSeconds);

		// Still set means the panel returned before rendering. Dropped so it
		// cannot hold the rotation on one panel forever.
		if (ScreenshotViewport == viewport) {
			ScreenshotViewport.reset();
			Say("screenshot skipped: that viewport did not render", LogLevel::Warning);
		}
	}

	void Editor::CollectScreenshot() {
		if (ScreenshotToken == 0) return;
		auto shot = engine::render::TakeSceneCapture(Renderer, ScreenshotToken);
		if (!shot) return;
		ScreenshotToken = 0;
		std::string failure;
		if (client::SaveScreenshot(std::move(*shot), failure)) {
			ScreenshotToastUntil = ImGui::GetTime() + client::SCREENSHOT_TOAST_SECONDS;
		} else {
			Say("screenshot not saved: " + failure, LogLevel::Error);
		}
	}

	void Editor::TakeWorldLens(const Store &store, engine::scene::Camera &lens) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		TakeWorldLens(
			store,
			active != nullptr && store.Alive(active->Entity) &&
					store.ClassOf(active->Entity) == engine::scene::WorldCameraClass()
				? active->Entity
				: engine::scene::WorldCameraOf(store),
			lens
		);
	}

	void Editor::TakeWorldLens(const Store &store, Entity camera, engine::scene::Camera &lens) {
		const auto *component = store.Get<engine::scene::Camera>(camera);
		float far = lens.FarPlane;
		if (engine::scene::HasSmoothTerrain(store))
			far = std::max(far, engine::scene::SmoothTerrainSettings(store).Horizon);
		// Bodies are seen across space, from anywhere. What lies past the far plane gets no light.
		constexpr float ACROSS_SPACE = 1.0e9f;
		if (engine::scene::PlanetsOf(store).Any()) far = std::max(far, ACROSS_SPACE);
		if (component != nullptr) {
			lens = *component;
			if (component->FarPlane != engine::scene::Camera{}.FarPlane) return;
		}
		lens.FarPlane = far;
	}

	void Editor::PresentViewport(size_t viewport, float frameSeconds) {
		ENGINE_PROFILE_DYNAMIC(
			"viewport", std::string_view(ViewportTitle(viewport)), engine::core::ProfileCategory::Render
		);
		ViewportState *extra = ExtraAt(viewport);
		const bool drawingSecond = extra != nullptr;
		ViewportDiagnostics &diagnostics = drawingSecond ? extra->Diagnostics : MainViewportDiagnostics;

		// **The second panel defaults to a *different* world, not to the active
		// one.** Two viewports showing the same world is one view drawn twice
		// at half the rate - strictly worse than one viewport, and the first
		// thing somebody opening the second one would see. Where there is only
		// one world it follows the active one, because a blank panel is worse
		// than a duplicate.
		if (drawingSecond && !extra->World.IsValid()) {
			for (const WorldId id : Universe->Worlds()) {
				if (id != Active) {
					extra->World = id;
					break;
				}
			}
		}

		const bool drawingWorld = drawingSecond ? extra->Open : ShowViewport;
		const WorldId shown =
			drawingWorld ? (drawingSecond ? (extra->World.IsValid() ? extra->World : Active) : Active)
						 : WorldId{};
		const bool runtimeWorld = shown.IsValid() && (IsRunning(shown) || IsReplicaWorld(shown));
		WorldId visual = VisualWorldOf(shown);
		if (!visual.IsValid() && LastPostProcessShader.IsValid()) {
			Renderer.ClearPostProcessShader();
			LastPostProcessShader = {};
		}

		// **Resolved before anything presents, because `PreRender` reads it.**
		// It used to be worked out after the present call, which was harmless
		// while nothing in that phase cared where the viewport was looking from.
		// `aim-surface-cameras` does: a mirror reflects the eye, so a phase that
		// ran before the eye was known would reflect through last frame's.
		// **The scene's camera when one is being looked through.** The free
		// camera is what an editor flies; a `Camera` instance is content, and
		// moving content should move what a viewport showing it draws - which
		// it did not, and which is why the instance looked broken.
		engine::core::CFrame eye = drawingSecond ? extra->Frame : CameraFrame;
		float reach = drawingSecond ? extra->Speed : CameraSpeed;

		const Entity follow = drawingSecond ? extra->Follow : FollowCamera;

		// The free camera flies through wormhole mouths: its move this frame is
		// carried through any throat it enters, and the carried pose becomes the
		// camera's, so the next move starts from it. While inside, the lighting
		// below draws the frame from the throat (`WormholeEye`).
		const bool freeEye =
			follow == NULL_ENTITY && shown.IsValid() && !IsReplicaWorld(shown) && !Universe->IsRemote(shown);
		if (FreeEyes.size() <= viewport) FreeEyes.resize(viewport + 1);
		FreeEye &freeRide = FreeEyes[viewport];
		if (!freeEye || freeRide.World != shown) freeRide = FreeEye{shown, {}};
		if (freeEye) {
			Universe->Enter(shown, [&](const Store &store) {
				eye = engine::physics::RideFreeEye(store, freeRide.Ride, eye);
			});
			(drawingSecond ? extra->Frame : CameraFrame) = eye;
		}
		if (!runtimeWorld && follow != NULL_ENTITY && shown.IsValid()) {
			bool followed = false;
			Universe->Enter(shown, [&](Store &store) {
				if (!store.Alive(follow)) {
					return;
				}
				if (const auto *transform = store.Get<engine::scene::Transform>(follow)) {
					eye = transform->Frame;
					followed = true;
				}
			});

			if (!followed) {
				// The camera was deleted, or the viewport was pointed at another
				// world. Dropped rather than left pointing at a dead handle,
				// which would freeze the view where the camera used to be.
				if (drawingSecond) {
					extra->Follow = NULL_ENTITY;
				} else {
					FollowCamera = NULL_ENTITY;
				}
			}
		}
		engine::render::SceneTarget &target = drawingSecond ? extra->Target : WorldTarget;

		engine::scene::Camera lens;
		lens.FarPlane = std::max(Prefs.ViewDistance, reach * 40.0f);

		// A followed camera brings its own field of view and clip planes: those
		// are its properties, and looking through it while ignoring them would
		// be looking through something else.
		if (!runtimeWorld && follow != NULL_ENTITY && shown.IsValid()) {
			Universe->Enter(shown, [&](Store &store) {
				if (store.Alive(follow)) {
					if (const auto *component = store.Get<engine::scene::Camera>(follow)) {
						lens = *component;
					}
				}
			});
		}
		if (!IsReplicaWorld(shown) && (runtimeWorld || follow == NULL_ENTITY) && shown.IsValid()) {
			Universe->Enter(shown, [&](Store &store) { TakeWorldLens(store, lens); });
		}

		// A flat view is this panel's way of looking, laid over the camera it looks
		// through. That camera keeps the lens it was authored with. A client's camera
		// moves while its world presents, so that one is flattened after it.
		if (!IsReplicaWorld(shown)) FlattenView(viewport, eye, lens);

		// A replica owns its own camera, while the server panel keeps its free
		// camera. The latter is editor session state, so it must survive a window
		// focus change instead of being replaced with the server script camera.
		if (IsReplicaWorld(shown)) {
			Universe->Enter(shown, [&](Store &store) {
				const Entity camera = RuntimeCameraOf(store);
				if (camera == NULL_ENTITY) {
					return;
				}
				eye = store.Get<engine::scene::Transform>(camera)->Frame;
				lens = *store.Get<engine::scene::Camera>(camera);
			});
		}

		// **A screenshot is this camera at 1920x1080.** The lens is already a
		// per-frame copy, so overriding its image size here is the temporary
		// camera: same pose, field of view and clip planes, its own extent. The
		// panel sets its own size again next frame.
		const bool screenshotFrame = ScreenshotViewport == viewport && ScreenshotToken == 0;
		if (screenshotFrame) {
			lens.ImageWidth = client::SCREENSHOT_WIDTH;
			lens.ImageHeight = client::SCREENSHOT_HEIGHT;
			lens.MaxImageWidth = client::SCREENSHOT_WIDTH;
			lens.MaxImageHeight = client::SCREENSHOT_HEIGHT;
		}

		// **Native resolution means the device's pixels, past the camera's
		// ceiling.** The ceiling is there to keep an editor panel cheap; an
		// author who asked to see a 4K console's cost asked to pay it.
		const DeviceEmulation &device = PanelPreview(viewport).Device;
		if (device.Active() && device.NativeResolution && !screenshotFrame) {
			lens.MaxImageWidth = std::max(lens.MaxImageWidth, target.Width);
			lens.MaxImageHeight = std::max(lens.MaxImageHeight, target.Height);
		}

		const ViewportTargetSize targetSize = ResolveViewportTargetSize(
			target.Width,
			target.Height,
			lens.ImageWidth,
			lens.ImageHeight,
			lens.MaxImageWidth,
			lens.MaxImageHeight
		);
		target.Width = targetSize.Width;
		target.Height = targetSize.Height;

		// The replica still presents its local camera, predicted rows and UI. The
		// authority is then presented from that resolved eye and supplies the one
		// shared visual scene. Presenting is PreRender only, so this does not tick
		// either world twice.
		std::optional<engine::scene::ActiveCamera> restoreRuntimeCamera;
		std::optional<engine::scene::ViewEye> previousViewEye;
		bool clearViewEye = false;
		// Its other panels may have been drawn since, or this one last many frames ago.
		const float visualSeconds = State->PresentedTime.Take(visual);
		engine::core::CFrame behaviourEye;
		{
			ENGINE_PROFILE_CAT("present views", engine::core::ProfileCategory::ECS);
			// A client's scripts read the size of the panel they are shown in, as
			// they read a window's. Written on the replica's own camera, which the
			// per-frame eye below never replaces for longer than this block. A
			// screenshot's size is not the panel's, so no script hears of it.
			if (IsReplicaWorld(shown) && !screenshotFrame) {
				Universe->Enter(shown, [&](Store &store) {
					(void)engine::scene::SetViewportSize(
						store, targetSize.Width, targetSize.Height, DeviceCanvas(viewport)
					);
				});
			}
			if (shown.IsValid() && shown != visual) {
				Universe->Present(
					shown,
					State->PresentedTime.Take(shown),
					PresentationAlpha(Advancing, Universe->StateOf(shown), Universe->AlphaOf(shown))
				);

				// `camera-control` runs during the replica's `PreRender`. Read the
				// result after that phase, not the transform that was left by the
				// previous frame. At a portal crossing the two transforms are in
				// different rooms, so one-frame staleness is an empty half-space
				// rather than a small visual lag.
				Universe->Enter(shown, [&](Store &store) {
					const auto *active = store.Resource<engine::scene::ActiveCamera>();
					if (active == nullptr || !store.Alive(active->Entity)) {
						return;
					}
					if (const auto *placement = store.Get<engine::scene::Transform>(active->Entity)) {
						eye = placement->Frame;
					}
					if (const auto *found = store.Get<engine::scene::Camera>(active->Entity)) {
						lens = *found;
					}
				});
			}

			// **An emulated headset draws from the head.** The camera is where
			// the player stands; the tracked head turns on top of it, which is
			// what a headset's head-locked camera does. Presentation only: the
			// camera row the scripts own is not moved.
			if (device.Active() && device.Offers(engine::scene::DeviceInput::Headset) &&
				IsReplicaWorld(shown)) {
				Universe->Enter(shown, [&](const Store &store) {
					if (const auto *headset = store.Resource<engine::scene::HeadsetState>()) {
						eye = eye * headset->Pose(engine::scene::UserCFrame::Head);
					}
				});
				const float fieldOfView = ResolveEmulatedDisplay(device, 1.0f, 1.0f).FieldOfViewRadians;
				if (fieldOfView > 0.0f) {
					lens.FieldOfViewRadians = fieldOfView;
				}
			}

			if (IsReplicaWorld(shown)) FlattenView(viewport, eye, lens);

			behaviourEye = diagnostics.ResolveBehaviourFrame(eye, [](engine::core::CFrame &) {});
			if (visual.IsValid() && Universe->IsRemote(visual)) {
				ReleaseViewerCamera(viewport);
			} else if (visual.IsValid()) {
				{
					ENGINE_PROFILE_CAT("viewport prepare camera", engine::core::ProfileCategory::ECS);
					const bool runtimeVisual = IsRunning(visual) || IsReplicaWorld(visual);
					bool borrowedEye = visual != shown;
					if (!runtimeVisual && follow != NULL_ENTITY && !borrowedEye) {
						Universe->Enter(visual, [&](const Store &store) {
							borrowedEye = follow != engine::scene::WorldCameraOf(store);
						});
					}
					if (runtimeVisual || borrowedEye) {
						// A viewport's aspect and a client panel's presentation eye are
						// frame-local facts. Restore the runtime camera after PreRender so
						// server scripts and other client panels keep their own state.
						Universe->Enter(visual, [&](Store &store) {
							if (const auto *active = store.Resource<engine::scene::ActiveCamera>();
								active != nullptr) {
								restoreRuntimeCamera = *active;
							}
						});
					}

					if (!runtimeVisual || visual != shown || !IsReplicaWorld(shown)) {
						// The authority uses its world camera for its own viewport and a
						// temporary eye for a client's camera-dependent surface views.
						EnsureViewerCamera(
							viewport,
							visual,
							behaviourEye,
							lens,
							runtimeVisual ? NULL_ENTITY : follow,
							borrowedEye
						);

						if (!borrowedEye) {
							Universe->Enter(visual, [&](Store &store) {
								const ViewerCamera &viewer = Viewers[viewport];
								if (viewer.World != visual || !store.Alive(viewer.Instance)) return;
								if (const auto *existing = store.Resource<engine::scene::ViewEye>();
									existing != nullptr && existing->Camera != NULL_ENTITY) {
									previousViewEye = *existing;
								}
								store.SetResource(
									engine::scene::ViewEye{viewer.Instance, behaviourEye, lens}
								);
								clearViewEye = true;
							});
						}

						if (!IsReplicaWorld(shown)) {
							// `EnsureViewerCamera` leaves an authored lens intact. Read it
							// back before building this panel's target and projection,
							// otherwise the rendered view keeps the default lens from before
							// the camera was prepared and FieldOfView appears to have no
							// effect. A replica panel instead owns its lens through its local
							// runtime camera; this generated authority camera only prepares
							// that world's surface views.
							Universe->Enter(visual, [&](Store &store) {
								const ViewerCamera &viewer = Viewers[viewport];
								if (viewer.World != visual || !store.Alive(viewer.Instance)) {
									return;
								}
								if (!runtimeWorld && follow != NULL_ENTITY && follow != viewer.Instance) {
									return;
								}
								TakeWorldLens(store, viewer.Instance, lens);
							});
							FlatnessOf(viewport).Apply(lens, Prefs.ViewDistance);
						}
					}

					// The requested panel extent belongs to this camera resource. Write
					// it after `EnsureViewerCamera`, which replaces the whole resource,
					// and before portal fitting reads its aspect ratio.
					if (target.IsValid()) {
						Universe->Enter(visual, [&](Store &store) {
							(void)engine::scene::SetViewportSize(
								store, target.Width, target.Height, DeviceCanvas(viewport)
							);
						});
					}

					// **The render gate rides along with it**, because
					// `client::InstallPresentation` registers `sync-rendered` in this
					// same phase. That is what makes an edited world work at all: it
					// never ticks, so a gate maintained by the simulation would leave a
					// part dragged into `Workspace` invisible until somebody pressed
					// play. See `scene/Visibility.hpp`.
					// **A world that is not being ticked is presented at one, not at
					// its accumulator.** Alpha is where *between* two ticks to draw,
					// and a world nothing advances has no next tick to draw towards -
					// its accumulator stops wherever it stopped, which is usually zero,
					// and zero means "draw the previous frame". `capture-previous` is a
					// `PreSimulation` system and `Present` runs `PreRender` alone, so
					// that previous frame is wherever each part was created: an edited
					// world drew every part at its birthplace while the selection
					// outline followed the real transform.
					//
					// **This asked `StateOf` alone and that was wrong for Edit mode**,
					// which is where an author spends most of their time.
					// `SyncWorldStates` leaves every world `Active` when nothing is
					// running, so the state said "ticking" while `Simulate` was
					// returning before the tick. `studio::PresentationAlpha` carries
					// the whole argument and is where it is now decided, because
					// nothing in this class is reachable from a test.
					// **After the world has been asked for its picture, so the bounds
					// are this frame's.** The queue is empty on every frame but the one
					// after a scene first builds itself, so this is a walk of an empty
					// vector.
					for (size_t index = 0; index < PendingFrame.size(); index++) {
						if (PendingFrame[index] != visual) {
							continue;
						}
						if (FrameWorldContents(visual)) {
							PendingFrame.erase(PendingFrame.begin() + static_cast<ptrdiff_t>(index));
						}
						break;
					}
				}
				ENGINE_PROFILE_CAT("world present", engine::core::ProfileCategory::ECS);
				PresentWithAnimationPreview(std::span(&visual, 1), [&] {
					Universe->Present(
						visual,
						visualSeconds,
						PresentationAlpha(Advancing, Universe->StateOf(visual), Universe->AlphaOf(visual))
					);
				});
			}
		}
		if ((restoreRuntimeCamera.has_value() || clearViewEye) && visual.IsValid() &&
			!Universe->IsRemote(visual)) {
			ENGINE_PROFILE_CAT("viewport restore camera", engine::core::ProfileCategory::ECS);
			Universe->Enter(visual, [&](Store &store) {
				if (restoreRuntimeCamera) store.SetResource(*restoreRuntimeCamera);
				if (previousViewEye) {
					store.SetResource(*previousViewEye);
				} else if (clearViewEye) {
					if (auto *eyeOverride = store.ResourceMutable<engine::scene::ViewEye>())
						eyeOverride->Camera = NULL_ENTITY;
				}
			});
		}

		const bool remoteEye = visual.IsValid() && Universe->IsRemote(visual);
		const engine::core::CFrame &cullingEye = behaviourEye;
		// Remember the exact eye the texture below is rendered from. A hosted
		// client may have moved its camera during `PreRender`; recording the eye
		// before that phase would project overlays through the previous room.
		if (viewport < Overlays.size()) {
			OverlaySlot &slot = Overlays[viewport];
			slot.PresentedFrame = eye;
			slot.PresentedLens = lens;
			// `visual` can be a replica's authority while this viewport's camera
			// belongs to the replica. Match `ViewportWorld` in ProjectionFor.
			slot.PresentedWorld = shown;
			slot.Presented = true;
		}

		const std::vector<engine::scene::DrawInstance> *instances = nullptr;
		std::vector<engine::core::CFrame> jointFrames;
		// Copies the rows of a list, unless they are the ones copied last. `revision` is
		// what the copy will be, or zero when nothing promises that. Says whether it did.
		const auto copyRows = [&](const engine::render::DrawList &list, uint64_t revision) {
			if (revision != 0 && State->DrawnCopy == revision) return false;
			DrawnInstances = list.Instances;
			State->DrawnCopy = revision;
			engine::core::Metrics::Count(
				"studio.viewport.instance_copy_bytes",
				static_cast<double>(list.Instances.size() * sizeof(engine::scene::DrawInstance))
			);
			return true;
		};
		const auto forgetRows = [&] {
			DrawnInstances.clear();
			State->DrawnCopy = 0;
		};
		if (!visual.IsValid() || remoteEye) forgetRows();
		// Whether the rows drawn are those of a client's own copy of the world, and not the
		// authority's.
		bool clientRows = false;
		if (visual.IsValid() && !remoteEye && shown != visual && IsReplicaWorld(shown) &&
			visual == VisualWorldOf(shown))
			Universe->Enter(shown, [&](Store &store) {
				clientRows = store.Resource<engine::render::DrawList>() != nullptr;
			});
		// `DrawList::RowsRevision` of the copy below, or zero once the copy is
		// edited in a way no revision describes.
		uint64_t drawnRevision = 0;
		// The post-skin deformers of the world whose rows are drawn, that world
		// and its clock, as the client collects them; and whether it has a
		// `SurfaceWetness`, which steps on the animation clock.
		engine::scene::MeshDeformRows deformRows;
		engine::core::Name deformWorld;
		double deformSeconds = 0.0;
		bool wetnessPresent = false;
		// Collects the deformers of `world`, whose rows were just copied, and
		// marks those rows (no stand-in levels, a WrinkleMesh's split mesh);
		// notes whether it has a `SurfaceWetness`.
		const auto collectDrawnWorld = [&](Store &store, WorldId world) {
			engine::scene::CollectMeshDeformers(store, deformRows);
			deformWorld = Universe->NameOf(world);
			deformSeconds = store.Time().Elapsed;
			engine::effects::CollectDecals(store, State->Decals);
			State->Decals.World = deformWorld;
			wetnessPresent = false;
			store.Each<const engine::scene::SurfaceWetness>([&](Entity, const auto &wetness) {
				wetnessPresent = wetnessPresent || wetness.Enabled;
			});
			if (deformRows.Rows.empty()) return;
			State->DrawnCopy = 0;
			const uint64_t changed = engine::render::ApplyMeshDeformers(DrawnInstances, deformRows);
			if (drawnRevision != 0)
				drawnRevision =
					engine::scene::NonzeroSignature(engine::scene::MixSignature(drawnRevision, changed));
		};

		// **Cleared before the world is asked, not inside the ask.** A viewport
		// with no world would otherwise keep whatever the last world it drew
		// held - a mirror in a scene that is no longer on screen, rendering into
		// a texture nothing samples, and a surface pass paid for every frame the
		// panel is empty.
		Surfaces.clear();
		bool particleFrameCollected = false;
		// Who works in the editor sees a script-built mesh some frames after it was made, and
		// the editor goes on. A picture somebody asked for has every mesh in it. A played
		// world and its replica hold the same ones, so what one of them made is kept for the
		// other.
		std::optional<engine::render::EditableMeshPacing> meshPacing;
		if (!Settings.Headless && FactoryHost == nullptr && Settings.Capture.empty())
			meshPacing.emplace(
				engine::render::EditableMeshPacing{.KeptBytes = size_t{64} << 20, .Eye = eye.Position}
			);
		State->DrawnRibbons = nullptr;
		State->Decals = {};
		Lights.clear();

		engine::scene::WorldLighting visualLighting;
		std::optional<engine::render::GpuParticleFieldView> gpuParticles;
		uint32_t visualSurfaceBounces = Renderer.SurfaceBounces();
		uint32_t visualSurfaceLimit = Renderer.SurfaceLimit();
		const bool particleWorldRunning = visual.IsValid() && IsRunning(visual);
		const bool clientPresentation = visual.IsValid() && ModeOf(visual) == RunMode::Play;
		const bool particlesEnabled =
			ShowParticleEmitters && (!clientPresentation || ClientSettings.EnableParticles);
		bool interfaceParticlesMoved = false;
		if (visual.IsValid() && !remoteEye) {
			ENGINE_PROFILE_CAT("viewport collect scene", engine::core::ProfileCategory::Render);
			const Name worldProfile = Universe->SettingsOf(visual).RenderingProfile;
			Universe->Enter(visual, [&](Store &store) {
				{
					ENGINE_PROFILE_CAT("viewport world sources", engine::core::ProfileCategory::Render);
					// Lighting is authored per world and Studio presents worlds without
					// going through client::Client. Resolve it here so editing the
					// service changes this viewport on the same frame.
					visualLighting = engine::scene::LightingOf(store);
					// The panel draws from its free camera, not the world camera, so
					// the throat state is the free camera's.
					if (freeEye && visual == shown) visualLighting.WormholeEye = {};
					if (freeEye && visual == shown && freeRide.Ride.Rider) {
						(void)engine::scene::WormholeEyeOf(
							*freeRide.Ride.Rider,
							std::span<const engine::scene::WormholeState>(
								visualLighting.Wormholes.data(), visualLighting.WormholeCount
							),
							visualLighting.WormholeEye
						);
					}
					FlatnessOf(viewport).ClearFog(visualLighting, Prefs.ViewDistance);
					Renderer.SetLighting(visualLighting);
					// sample definitions remain authority-owned; device state never enters
					// the replica.
					store.Observe<engine::scene::GpuParticleField>();
					store.Query<const engine::scene::GpuParticleField, const engine::scene::Transform>()
						.Without<engine::scene::OutsideWorld>()
						.Each([&](Entity instance, const auto &field, const auto &transform) {
							if (particlesEnabled && !gpuParticles && field.Enabled &&
								!field.SpawnSamples.empty() && engine::scene::ValidGpuParticleField(field))
								gpuParticles = engine::render::GpuParticleFieldView{
									field,
									transform.Frame,
									engine::scene::ResolveVectorField(store, instance),
									instance,
									store.ComponentChangeVersion<engine::scene::GpuParticleField>() + 1,
									store.Time().Elapsed,
									engine::world::WorldOriginOf(store)
								};
						});

					if (clientRows) {
						// Taken from the client's world below.
					} else if (const auto *list = store.Resource<engine::render::DrawList>()) {
						// Copied out rather than borrowed. The renderer's call
						// happens outside `Enter`, and a span into a store nobody
						// is inside is a pointer across a boundary that rule 3
						// exists to keep closed.
						{
							ENGINE_PROFILE_CAT(
								"viewport copy instances", engine::core::ProfileCategory::Render
							);
							(void)copyRows(*list, list->RowsRevision);
							drawnRevision = list->RowsRevision;
						}
						{
							ENGINE_PROFILE_CAT("viewport copy joints", engine::core::ProfileCategory::Render);
							jointFrames = list->JointFrames;
							engine::core::Metrics::Count(
								"studio.viewport.joint_copy_bytes",
								static_cast<double>(list->JointFrames.size() * sizeof(engine::core::CFrame))
							);
						}
						collectDrawnWorld(store, visual);
					} else {
						forgetRows();
					}
				}

				// **The surface cameras, which the studio was never asking
				// for.** `Renderer::Render` takes them and the editor passed
				// nothing - so the surface pass never ran, no texture was ever
				// written, and a `Part` naming one sampled nothing. The mirror
				// example looked like a bug in the mirror: the frame was there,
				// the pane was empty, and the world behind it was rendering
				// perfectly.
				//
				// `client::CollectSurfaceViews` is the same call the client
				// makes; a second way of finding a scene's surface cameras would
				// be a second thing to keep in step with what `SurfaceSize` and
				// `Surface` mean.
				{
					ENGINE_PROFILE_CAT("collect surfaces", engine::core::ProfileCategory::Portals);
					(void)client::CollectSurfaceViews(store, Surfaces);
				}

				// **The other four spans a frame is made of, which this program
				// never gathered.** `render::View` takes instances, surfaces,
				// foreign rows, portals, particles, ribbon vertices, ribbon runs
				// and lights; the editor filled the first four and left the rest
				// default-constructed, and an omitted span is an empty span
				// rather than an error. So a `ParticleEmitter` emitted into
				// nothing here, a `Beam` and a `Trail` drew nothing, and a scene
				// lit by `PointLight`s alone came out black - three features
				// that worked under `client --script` and looked broken in the
				// one program they are authored in.
				{
					ENGINE_PROFILE_CAT("collect effects", engine::core::ProfileCategory::Particles);

					if (particlesEnabled) {
						// Edit worlds run PreRender but no simulation phases. Advance
						// the same resident system the client uses after attachments
						// have resolved, then select only enabled emitters placed on a
						// PVInstance or an Attachment beneath one. A running or paused
						// world already owns its particle clock and is never stepped
						// here.
						{
							ENGINE_PROFILE_CAT("preview particles", engine::core::ProfileCategory::Particles);
							const engine::game::SprayView sprayView{
								eye,
								lens,
								static_cast<float>(target.Width) /
									static_cast<float>(std::max(target.Height, 1u)),
								true
							};
							(void)AdvanceStudioParticlePreview(
								store, visualSeconds, particleWorldRunning, particlesEnabled, &sprayView
							);
						}
					}

					// **Detached from the pool, for the reason `drawn` gives one
					// screen up:** `Renderer::Render` happens outside this `Enter`,
					// and a `ParticleBatch` points at a block the world may reclaim
					// the moment the tick resumes. Copying the batches alone would
					// copy the pointers.
					{
						ENGINE_PROFILE_CAT("effect particles", engine::core::ProfileCategory::Particles);
						engine::render::ParticleFrame &frame = ParticleFrames[Universe->NameOf(visual)];
						(void)CollectStudioParticleBatches(
							store, frame, particlesEnabled, particleWorldRunning
						);
						DrawnParticles = &frame;
					}
					particleFrameCollected = true;
					{
						ENGINE_PROFILE_CAT(
							"effect particles detach", engine::core::ProfileCategory::Particles
						);
						DrawnParticles->Detach();
					}

					{
						ENGINE_PROFILE_CAT("effect ribbons", engine::core::ProfileCategory::Particles);
						auto &ribbons = State->Ribbons[Universe->NameOf(visual)];
						(void)engine::effects::BuildRibbons(
							store, eye.Position, float(store.Time().Elapsed), ribbons
						);
						State->DrawnRibbons = &ribbons;
					}
				}

				// **How deep this world's mirrors go, pushed with the world that
				// says it.** The number is `workspace.SurfaceBounces`, a fact
				// about the scene rather than about the editor - so it
				// arrives per panel, beside the surface cameras it governs, and
				// not once at startup where the first world drawn would take it
				// back.
				//
				// **`--surface-bounces` wins where it was given**, because a run
				// that pins the number is somebody comparing two depths and a
				// world quietly restoring its own would make the comparison a
				// lie.
				const int32_t bounces = Settings.SurfaceBounces > 0
											? static_cast<int32_t>(Settings.SurfaceBounces)
											: engine::scene::SurfaceBouncesOf(store);
				visualSurfaceBounces = static_cast<uint32_t>(std::max(bounces, 0));
				Renderer.SetSurfaceBounces(visualSurfaceBounces);

				// **And how many panes it draws at once**, which is the other half of
				// what a hall of mirrors costs: the depth above says how deep a chain
				// resolves and this says how many chains there are. Read from the
				// world every frame for the bounce setting's reason - a script may
				// change it at any time, and once at startup would let the first
				// world drawn set it for every world after.
				//
				// **No session override beside it, deliberately.** `--surface-bounces`
				// exists because somebody comparing two depths needs the world to stop
				// arguing; there is no equivalent measurement for the count, and a
				// flag with no use is a flag that goes stale.
				visualSurfaceLimit = static_cast<uint32_t>(std::max(engine::scene::SurfaceLimitOf(store), 0));
				Renderer.SetSurfaceLimit(visualSurfaceLimit);

				// **The shaders this world names, resolved before the frame that
				// draws with them, through the same `render::PrepareWorldShaders`
				// the client runs.** The editor needs it more: this is where a
				// `ShaderScript` is authored, so an edit that did not reach a
				// pipeline until the game was launched would make the property
				// look broken.
				//
				// Keyed by the visual world, so worlds drawn in turn never evict
				// each other's modules or pipelines, while a Play replica shares
				// its authority's. Views find them by world name
				// (`SetShaderOwnersFollowWorlds`); meshes and imported textures
				// stay shared.
				const engine::core::Name shaderOwner = Universe->NameOf(visual);
				{
					ENGINE_PROFILE_CAT("shaders", engine::core::ProfileCategory::Render);
					const engine::render::ShaderEdits edits = ShaderEditsNow();
					// Panels take turns with one interface pass. Whose shaders it draws with belongs to
					// this panel's interface signature, and is no change of what every panel shows.
					GameInterface.SetContentOwner(shaderOwner);
					if (engine::render::PrepareWorldShaders(
							store,
							shaderOwner,
							Shaders,
							Renderer,
							&GameInterface,
							!clientPresentation || ClientSettings.EnablePostProcessing,
							edits
						))
						VisualResourceRevision++;
					// A Play client view draws the replica's rows, which name
					// the replica as their world, so its shaders are prepared
					// under that name too. Same text, so no second compile.
					if (shown.IsValid() && shown != visual && !Universe->IsRemote(shown))
						Universe->Enter(shown, [&](Store &replica) {
							GameInterface.SetContentOwner(Universe->NameOf(shown));
							if (engine::render::PrepareWorldShaders(
									replica,
									Universe->NameOf(shown),
									Shaders,
									Renderer,
									&GameInterface,
									!clientPresentation || ClientSettings.EnablePostProcessing,
									edits
								))
								VisualResourceRevision++;
						});
					LastPostProcessShader = Renderer.PostProcessShaderName(
						IsReplicaWorld(shown) ? Universe->NameOf(shown) : shaderOwner
					);
				}

				// **The geometry and the pictures a script built, uploaded
				// before the frame that draws them.** The same pair
				// `client::Client` runs, beside the shader refresh above and
				// for the identical reason - and the editor was running
				// neither.
				//
				// What that looked like was not a degraded picture but no
				// picture: `MeshPart.MeshId` was `editable-mesh://N`, nothing
				// had ever registered that name, and the part drew nothing at
				// all. So the live mesh and painted target in `Workshop.luau` were
				// blank in the one program they are authored in while being
				// correct under `client --script`, and `StressMirrors.luau` -
				// whose solid core is an `EditableMesh` - was a shell of
				// floating tiles here and a ball there.
				//
				// `Refresh` is an integer compare per mesh on a world nobody is
				// editing, which is `scene::EditableMesh::Revision`'s whole
				// job.
				{
					ENGINE_PROFILE_CAT("editable upload", engine::core::ProfileCategory::Assets);
					{
						ENGINE_PROFILE_CAT("editable meshes", engine::core::ProfileCategory::Assets);
						if (!clientPresentation || ClientSettings.EnableEditableMeshes) {
							VisualResourceRevision += EditableMeshes.Refresh(
														  store,
														  Renderer,
														  Universe->NameOf(visual),
														  meshPacing ? &*meshPacing : nullptr
													  ) > 0
														  ? 1u
														  : 0u;
						} else {
							VisualResourceRevision +=
								EditableMeshes.RefreshLods(store, Renderer, Universe->NameOf(visual)) > 0
									? 1u
									: 0u;
						}
					}
					{
						ENGINE_PROFILE_CAT("editable images", engine::core::ProfileCategory::Images);
						if (!clientPresentation || ClientSettings.EnableEditableImages) {
							const auto uploaded =
								EditableImages.Refresh(store, Renderer, Universe->NameOf(visual));
							VisualResourceRevision += uploaded > 0 ? 1u : 0u;
						}
					}
					engine::render::SyncSurfaceWetness(Renderer, store, Universe->NameOf(visual));
					engine::render::SyncWater(Renderer, store, Universe->NameOf(visual));
					engine::render::PublishMeshDeformReadbacks(Renderer, store, Universe->NameOf(visual));

					// **And the collision shapes, which the editor needs on a
					// world that is not ticking.** An edited or paused world never
					// ticks, and the collider view is exactly the thing somebody
					// opens to ask what a script-built mesh collides as. One that
					// runs is left alone: its tick bakes them, a share at a time,
					// and a bake from a drawn frame would make the simulation follow
					// the frame rate. A bake moves the shape table that static
					// colliders point into, so physics is told to resolve them again
					// before it steps.
					if (!IsActivelyRunning(visual)) {
						ENGINE_PROFILE_CAT("editable collision", engine::core::ProfileCategory::Assets);
						const size_t baked = engine::scene::RefreshEditableMeshCollision(store) +
											 engine::scene::RefreshCompoundShapes(store);
						if (baked != 0) engine::physics::MarkCollisionShapesChanged(store);
						(void)engine::physics::SyncFittedCollision(store);
					}
				}

				// One frame is installed for a world, so every panel on a world in Play shows it as
				// the client would.
				const engine::render::WorldFrame selected = engine::render::WorldFrameOf(
					store, worldProfile, clientPresentation ? ClientSettings.Upscale : Prefs.Upscale
				);
				engine::render::WorldFrame &installed = PipelineRequested[visual.Index];
				if (PipelineSelected.find(visual.Index) == PipelineSelected.end() || installed != selected) {
					installed = selected;
					PipelineSelected[visual.Index] = engine::render::InstallWorldFrame(
						RenderingProfiles, Renderer, visual.Index, selected
					);
					VisualResourceRevision++;
				}
			});
		}
		// A play viewport presents authority geometry, but its viewport frames and
		// local parts draw meshes and images from the displayed client world. Upload
		// that store under its own residency name, which is where they are looked up.
		if (shown.IsValid() && shown != visual && IsReplicaWorld(shown)) {
			ENGINE_PROFILE_CAT("client editable upload", engine::core::ProfileCategory::Assets);
			Universe->Enter(shown, [&](Store &store) {
				const engine::core::Name owner = Universe->NameOf(shown);
				if (ClientSettings.EnableEditableMeshes) {
					ENGINE_PROFILE_CAT("editable meshes", engine::core::ProfileCategory::Assets);
					const size_t meshes =
						EditableMeshes.Refresh(store, Renderer, owner, meshPacing ? &*meshPacing : nullptr);
					VisualResourceRevision += meshes > 0 ? 1u : 0u;
				}
				if (!ClientSettings.EnableEditableImages) return;
				ENGINE_PROFILE_CAT("editable images", engine::core::ProfileCategory::Images);
				const auto uploaded = EditableImages.Refresh(store, Renderer, owner);
				VisualResourceRevision += uploaded > 0 ? 1u : 0u;
			});
		}
		// After the scripts of a frame have run, so its inputs are drawn in that frame. A client's
		// panel looks graphs up in the client's world, whichever world its parts come from.
		if (shown.IsValid()) (void)RefreshLiveImageGraphs(std::array{shown});
		if (!particleFrameCollected) {
			DrawnParticles = nullptr;
		}

		GameInterfaceImageOwner = shown.IsValid() ? Universe->NameOf(shown) : engine::core::Name{};
		GameInterfaceImageFallbackOwner = visual.IsValid() ? Universe->NameOf(visual) : engine::core::Name{};
		const bool viewportGuiPresent =
			shown.IsValid() &&
			ViewportGuiSourceFor(IsRunning(shown), IsReplicaWorld(shown)) != ViewportGuiSource::None;
		if (shown.IsValid()) {
			ENGINE_PROFILE_CAT("viewport collect local scene", engine::core::ProfileCategory::Render);
			Universe->Enter(shown, [&](Store &store) {
				if (shown != visual && IsReplicaWorld(shown)) {
					// Lighting and skybox bindings are properties of the displayed
					// client world, even when its geometry comes from authority.
					visualLighting = engine::scene::LightingOf(store);
					FlatnessOf(viewport).ClearFog(visualLighting, Prefs.ViewDistance);
					Renderer.SetLighting(visualLighting);
				}
				// The interface is client-local even when its scene is authority-backed.
				// It is submitted from the replica store before that store boundary
				// closes; only copied draw rows leave the boundary.
				if (viewportGuiPresent && UploadVideos(store)) ++VisualResourceRevision;
				if (viewportGuiPresent && viewport < GuiLists.size() && target.IsValid()) {
					(void)ViewportImages.Render(
						Renderer,
						store,
						GuiLists[viewport].Commands(),
						PreviewSlot() + 1,
						{},
						GameInterfaceImageOwner
					);
					// Canvas points and target pixels differ on a scaled display.
					GameInterface.Submit(
						GuiLists[viewport].Commands(),
						GuiLists[viewport].Commands().CanvasSize,
						engine::core::Vector2{
							static_cast<float>(target.Width), static_cast<float>(target.Height)
						},
						store,
						GuiLists[viewport].Signature(),
						GuiLists[viewport].DamageValid(),
						GuiLists[viewport].Damage()
					);
					engine::effects::InterfaceParticleFrame &particles = GuiParticles[viewport];
					interfaceParticlesMoved = PreviewInterfaceParticles(
						store,
						GuiLists[viewport].Commands(),
						GuiLists[viewport].Signature(),
						engine::core::Clock::Seconds(),
						InterfacePreviewOf(
							particlesEnabled,
							IsRunning(shown) || IsReplicaWorld(shown),
							IsActivelyRunning(shown)
						),
						particles
					);
					GameInterface.SubmitParticles(particles);
				}

				if (shown != visual && !remoteEye) {
					if (const auto *list = store.Resource<engine::render::DrawList>()) {
						ENGINE_PROFILE_CAT("client visuals", engine::core::ProfileCategory::Render);
						if (IsReplicaWorld(shown) && visual == VisualWorldOf(shown)) {
							// a client draws its interpolated scene and local effects. the
							// authority still supplies authored programs and GPU sample tables.
							drawnRevision = list->RowsRevision == 0
												? 0
												: engine::scene::NonzeroSignature(
													  engine::scene::MixSignature(
														  list->RowsRevision, Universe->NameOf(shown).Id()
													  )
												  );
							if (copyRows(*list, drawnRevision))
								for (auto &instance : DrawnInstances)
									if (!instance.SourceWorld.IsValid())
										instance.SourceWorld = Universe->NameOf(shown);
							// The replica's rows deform and wet from its own
							// instances, and read back into them, as in a client.
							collectDrawnWorld(store, shown);
							engine::render::SyncSurfaceWetness(Renderer, store, Universe->NameOf(shown));
							engine::render::SyncWater(Renderer, store, Universe->NameOf(shown));
							engine::render::PublishMeshDeformReadbacks(
								Renderer, store, Universe->NameOf(shown)
							);
							jointFrames = list->JointFrames;
							engine::render::ParticleFrame &frame = ParticleFrames[Universe->NameOf(shown)];
							// A client's world is always live: a burst from a
							// disabled emitter shows there too.
							(void)CollectStudioParticleBatches(store, frame, particlesEnabled, true);
							frame.Detach();
							DrawnParticles = &frame;
							store.Observe<engine::scene::GpuParticleField>();
							bool localFieldCollected = false;
							store
								.Query<
									const engine::scene::GpuParticleField,
									const engine::scene::Transform>()
								.Without<engine::scene::OutsideWorld>()
								.Each([&](Entity instance, const auto &field, const auto &transform) {
									if (particlesEnabled && !localFieldCollected && field.Enabled &&
										!field.SpawnSamples.empty() &&
										engine::scene::ValidGpuParticleField(field)) {
										gpuParticles = engine::render::GpuParticleFieldView{
											field,
											transform.Frame,
											engine::scene::ResolveVectorField(store, instance),
											instance,
											store.ComponentChangeVersion<engine::scene::GpuParticleField>() +
												1,
											store.Time().Elapsed,
											engine::world::WorldOriginOf(store)
										};
										localFieldCollected = true;
									}
								});
							auto &ribbons = State->Ribbons[Universe->NameOf(shown)];
							(void)engine::effects::BuildRibbons(
								store, eye.Position, float(store.Time().Elapsed), ribbons
							);
							State->DrawnRibbons = &ribbons;
						} else {
							drawnRevision = 0;
							State->DrawnCopy = 0;
							AppendReplicaVisualInstances(
								Universe->NameOf(shown),
								list->Instances,
								DrawnInstances,
								list->JointFrames,
								&jointFrames
							);
						}
					}
				}
			});
		}

		if (visual.IsValid() && !remoteEye) {
			// The image host reuses these completed destination presentations.
			ENGINE_PROFILE_CAT("viewport portal destinations", engine::core::ProfileCategory::Portals);
			PresentPortalDestinations(visual);

			instances = &DrawnInstances;
		}

		if (diagnostics.FrustumLocked && instances != nullptr && target.IsValid() && target.Width > 0 &&
			target.Height > 0) {
			// The physical eye stays in `view.CameraFrame` so the author can inspect
			// holes. Submit only rows the captured frustum would see. The renderer
			// receives that same pose for its LOD selection below.
			(void)engine::render::CullForCamera(
				*instances,
				cullingEye,
				lens,
				static_cast<float>(target.Width) / static_cast<float>(target.Height),
				FrozenVisibleRows
			);
			FrozenVisibleInstances.clear();
			FrozenVisibleInstances.reserve(FrozenVisibleRows.size());
			for (const uint32_t row : FrozenVisibleRows) {
				FrozenVisibleInstances.push_back((*instances)[row]);
			}
			instances = &FrozenVisibleInstances;
			drawnRevision = 0;
		}

		// **Nothing here.** Both the local client camera and the authority viewer
		// are placed before their respective `Present` calls above, because
		// `aim-surface-cameras` runs in that phase and reflects through what it
		// names. Moving either after presentation makes the surface view one frame
		// stale.
		//
		// **`viewport` below chooses the surface textures as well as the
		// scene target, and the mirrors need it to.** The views collected above
		// were aimed from *this* panel's eye a few lines ago - the aim is world
		// state and one panel draws per frame, so it is correct at the moment it
		// is read and wrong by the time the next panel draws. What outlives the
		// frame is the texture, so that is what is kept per viewport: every panel
		// composites its panes from reflections taken for its own camera, and a
		// panel that is not this frame's shows its own last image rather than
		// another panel's current one. They shared one set until v0.75, and
		// flying either camera moved the mirrors in both windows.

		engine::core::Name selectedPipeline;
		if (visual.IsValid()) {
			const auto found = PipelineSelected.find(visual.Index);
			if (found != PipelineSelected.end()) {
				selectedPipeline = found->second;
			}
		}
		engine::render::View view;
		std::vector<uint32_t> hiddenEyeRows;
		{
			ENGINE_PROFILE_CAT("build render view", engine::core::ProfileCategory::Render);
			diagnostics.ApplyCameraFrames(view, eye, cullingEye);
			view.Camera = lens;
			view.Instances = instances != nullptr ? std::span<const engine::scene::DrawInstance>(*instances)
												  : std::span<const engine::scene::DrawInstance>{};
			view.InstanceRevision = instances != nullptr ? drawnRevision : 0;
			view.JointFrames = jointFrames;
			view.Surfaces = Surfaces;
			view.MeshDeformers = deformRows.Rows;
			view.ContactBricks = deformRows.Bricks;
			view.DeformSeconds = deformSeconds;
			view.MeshDeformWorld = deformWorld;
			// Wet surfaces change on the clock alone, so the cached scene must not hold.
			view.RainSeconds = wetnessPresent ? AnimationSeconds : 0.0;
			if (DrawnParticles != nullptr) {
				view.Particles = DrawnParticles->Batches;
				view.ParticleRevision = DrawnParticles->Revision;
				view.ParticleLayoutRevision = DrawnParticles->LayoutRevision;
				view.ParticleResidentRevision = DrawnParticles->ResidentRevision;
				view.ParticlePool = DrawnParticles->Pool;
				view.ParticleBlocks = DrawnParticles->BlockCount;
				view.ParticleOrigin = DrawnParticles->Origin;
				view.ParticleBirths = DrawnParticles->Births;
			}
			// Every surface and nested camera in this render reads the same prepared
			// displayed pool. `Renderer::PrepareParticles` consumes the delta on the
			// first view for this logical world and reuses that result for the rest.
			view.ParticleDelta = visualSeconds;
			if (State->DrawnRibbons != nullptr) {
				view.RibbonVertices = State->DrawnRibbons->Vertices;
				view.RibbonRuns = State->DrawnRibbons->Runs;
				view.RibbonFaces = &State->DrawnRibbons->Faces;
			}
			view.Target = drawingWorld && target.IsValid() ? &target : nullptr;
			view.Slot = viewport;
			view.Pipeline = selectedPipeline;
			if (const auto asked =
					visual.IsValid() ? PipelineRequested.find(visual.Index) : PipelineRequested.end();
				asked != PipelineRequested.end() && asked->second.Upscale)
				view.UpscaledLines = static_cast<uint32_t>(asked->second.Upscale->TargetLines);
			view.World = visual.IsValid() ? visual.Index : 0;
			view.WorldName = visual.IsValid() ? Universe->NameOf(visual) : engine::core::Name{};
			view.ImageGraphWorldName = IsReplicaWorld(shown) ? Universe->NameOf(shown) : view.WorldName;
			// Highlights in the drawn world, and in a replica whose rows are
			// drawn under its own name.
			State->Highlights.Clear();
			if (visual.IsValid() && !remoteEye)
				Universe->Enter(visual, [&](Store &store) {
					engine::gui::CollectHighlights(store, {}, State->Highlights);
				});
			if (shown.IsValid() && shown != visual && !Universe->IsRemote(shown)) {
				Universe->Enter(shown, [&](Store &store) {
					engine::gui::CollectHighlights(store, Universe->NameOf(shown), State->ReplicaHighlights);
				});
				engine::gui::AppendHighlights(State->Highlights, State->ReplicaHighlights);
			}
			view.Highlights = State->Highlights.Styles;
			view.HighlightSources = State->Highlights.Sources;
			view.Decals = &State->Decals;
			if (IsReplicaWorld(shown)) {
				Universe->Enter(shown, [&](const Store &store) {
					engine::render::SelectFirstPersonBody(store, view);
				});
				const uint64_t inputEyeRig = view.EyeRig;
				if (visual != shown && view.EyePlayer) {
					// A mapped eye hides the same player in the displayed world's rig.
					if (visual.IsValid() && !remoteEye)
						Universe->Enter(visual, [&](Store &store) {
							engine::render::ResolveEyeBody(store, view);
						});
					const auto inputWorld = Universe->NameOf(shown);
					for (size_t index = 0; index < view.Instances.size(); ++index) {
						const auto &row = view.Instances[index];
						if (row.Rig == inputEyeRig && row.SourceWorld == inputWorld)
							hiddenEyeRows.push_back(static_cast<uint32_t>(index));
					}
					view.EyeHiddenRows = hiddenEyeRows;
				}
			}
			view.GpuParticles = std::move(gpuParticles);
			const WorldId layers = IsReplicaWorld(shown) && visual == VisualWorldOf(shown) ? shown : visual;
			view.ParticleWorld = layers.IsValid() ? layers.Index : 0;
			view.ParticleWorldName = layers.IsValid() ? Universe->NameOf(layers) : engine::core::Name{};
			if (layers.IsValid() && !Universe->IsRemote(layers)) {
				Universe->Enter(layers, [&](Store &store) {
					auto &bodies = State->BodyFields[view.ParticleWorldName];
					engine::render::CollectGpuBodyFields(store, bodies);
					view.Bodies = bodies;
					auto &groups = State->Groups[view.ParticleWorldName];
					engine::render::CollectInstanceGroups(store, groups);
					view.Groups = groups;
					auto &obstacles = State->BodyObstacles[view.ParticleWorldName];
					engine::render::CollectGpuBodyObstacles(store, bodies, obstacles);
					view.BodyObstacles = &obstacles;
					auto &foliage = State->Foliage[view.ParticleWorldName];
					engine::render::CollectFoliage(store, foliage);
					view.Foliage = foliage;
					auto &ground = State->Ground[view.ParticleWorldName];
					engine::render::CollectTerrain(store, ground);
					view.Terrain = ground ? &*ground : nullptr;
					ENGINE_PROFILE_CAT("effect lights and volumes", engine::core::ProfileCategory::Render);
					std::span<const engine::core::AABB> receivers;
					engine::render::LightReceivers *seen = nullptr;
					static thread_local std::vector<engine::render::SceneLight> restOfLights;
					if (target.IsValid() && target.Width > 0 && target.Height > 0) {
						ENGINE_PROFILE_CAT(
							"effect lights and volumes.receivers", engine::core::ProfileCategory::Render
						);
						seen = &State->LightReceivers[viewport];
						receivers = seen->Collect(
							store,
							DrawnInstances,
							engine::graph::Frustum::FromViewProjection(
								engine::scene::ResolveCamera(
									cullingEye,
									lens,
									static_cast<float>(target.Width) / static_cast<float>(target.Height)
								)
									.ViewProjection
							),
							drawnRevision
						);
					}
					{
						ENGINE_PROFILE_CAT(
							"effect lights and volumes.volumes", engine::core::ProfileCategory::Render
						);
						visualLighting.VolumeCount = engine::scene::ResolveVolumes(
							store,
							engine::render::VolumeSightOf(
								cullingEye,
								lens,
								target.Height > 0
									? static_cast<float>(target.Width) / static_cast<float>(target.Height)
									: 0.0f
							),
							visualLighting.Volumes
						);
					}
					{
						ENGINE_PROFILE_CAT(
							"effect lights and volumes.lights", engine::core::ProfileCategory::Render
						);
						// Only fog asks for the lamps that do not fit.
						restOfLights.clear();
						(void)engine::render::CollectLights(
							store,
							cullingEye.Position,
							receivers,
							Lights,
							visualLighting.VolumeCount > 0 ? &restOfLights : nullptr,
							seen
						);
					}
					view.Glow = State->Glows[viewport].Update(
						restOfLights,
						std::span(visualLighting.Volumes).first(visualLighting.VolumeCount),
						cullingEye.Position
					);
				});
			}
			ResolveAdornments(viewport, layers, view);
			view.Lights = Lights;
			view.Lighting = visualLighting;
			// Depth of field is a lens setting for a game camera. Studio's free
			// camera flies anywhere, so a fixed focus distance blurred most of
			// what an author looks at. Replica views and a followed camera keep it.
			if (!IsReplicaWorld(shown) && follow == NULL_ENTITY) view.Lighting.DepthOfFieldIntensity = 0.0f;
			view.OverrideLighting = true;

			// **The grid is drawn by the renderer now and not by the overlay**, so
			// that the geometry in front of it hides it. `ConfigureGroundGrid`
			// carries the settings and the two cases where it stays off; the
			// overlay keeps the always-on-top copy for the length of a drag.
			ConfigureGroundGrid(view, shown);

			// **The world goes flat while the collider view is open.** A wireframe
			// over a textured scene is a wireframe over a photograph and the shape
			// somebody opened the view to check is the thing they cannot pick out of
			// it. `render::Renderer::SetUntextured` is a binding rather than a
			// pipeline, so this costs a branch per draw and nothing when it is off.
			//
			// Set per frame rather than when the menu is clicked, because it is the
			// renderer's state and the renderer is shared: a preview render or
			// another panel would otherwise inherit whatever the last click left.
			Renderer.SetUntextured(ShowColliders && ColliderHideTextures);
			Renderer.SetImpostorView(TintImpostors, ForceImpostors);
		}

		// Before the panel's own frame, which shows the pictures. An authority
		// world's rows look a picture up under their own world, so it is published
		// there as well as under the replica's.
		if (const WorldId pictured = IsReplicaWorld(shown) && visual == VisualWorldOf(shown) ? shown : visual;
			drawingWorld && !remoteEye && pictured.IsValid() && !Universe->IsRemote(pictured) &&
			target.IsValid()) {
			const std::array owners{Universe->NameOf(pictured), Universe->NameOf(visual)};
			Universe->Enter(pictured, [&](Store &store) {
				const size_t next = engine::render::RENDER_CAMERA_SLOT +
									State->RenderCameras.size() * engine::render::MAX_RENDER_CAMERAS;
				auto &cameras = State->RenderCameras.try_emplace(store.Identity(), next).first->second;
				const bool hasGui = viewportGuiPresent && viewport < GuiLists.size() &&
									!GuiLists[viewport].Commands().Commands.empty();
				(void)cameras.Render(
					Renderer,
					store,
					{.Displayed = view,
					 .Lighting = visualLighting,
					 .Extent = {static_cast<float>(target.Width), static_cast<float>(target.Height)},
					 .Seconds = AnimationSeconds,
					 .Owners = std::span(owners).first(pictured == visual ? 1 : 2),
					 .Spatial = hasGui ? &GameInterface : nullptr}
				);
			});
		}

		if (drawingWorld && !remoteEye && !IsReplicaWorld(shown)) StepLightProbes(visual, view);

		if (PortalImages && drawingWorld && remoteEye && shown.IsValid() && target.IsValid()) {
			ENGINE_PROFILE_CAT("viewport portal images", engine::core::ProfileCategory::Portals);
			engine::render::View remote;
			diagnostics.ApplyCameraFrames(remote, eye, cullingEye);
			remote.Camera = lens;
			remote.EyePlayer = view.EyePlayer;
			remote.Target = view.Target;
			remote.Slot = view.Slot;
			const auto now = std::chrono::steady_clock::now();
			(void)PortalImages->SubmitEye(
				shown,
				{Universe->NameOf(visual), visual},
				remote,
				{.Width = static_cast<uint32_t>(target.Width),
				 .Height = static_cast<uint32_t>(target.Height)},
				now
			);
			PortalImages->Pump(frameSeconds, 1, now);
			remote.EyeImage = PortalImages->Image(remote.Slot, remote.EyeImageKey);
			view = std::move(remote);
			Renderer.SetAnimationTime(AnimationSeconds);
		} else if (PortalImages && drawingWorld && visual.IsValid() && target.IsValid()) {
			auto sourceView = view;
			sourceView.Instances = DrawnInstances;
			client::UpdatePortalImages(
				*Universe,
				*PortalImages,
				visual,
				sourceView,
				{.Width = static_cast<uint32_t>(target.Width),
				 .Height = static_cast<uint32_t>(target.Height)},
				PresentationAlpha(Advancing, Universe->StateOf(visual), Universe->AlphaOf(visual)),
				std::chrono::steady_clock::now()
			);
			Renderer.SetAnimationTime(AnimationSeconds);
			view.Surfaces = Surfaces;
		} else if (PortalImages) {
			PortalImages->RemoveViewport(viewport);
			PortalImages->Pump(frameSeconds, 1, std::chrono::steady_clock::now());
			Renderer.SetAnimationTime(AnimationSeconds);
		}

		const uint64_t animationSignature = Renderer.DrawnAnimationSignature(AnimationSeconds);
		const bool gameInterfacePresent = viewportGuiPresent && viewport < GuiLists.size() &&
										  !GuiLists[viewport].Commands().Commands.empty();
		const uint64_t gameInterfaceSignature =
			gameInterfacePresent
				? engine::scene::MixSignature(
					  engine::scene::MixSignature(
						  engine::scene::MixSignature(GuiLists[viewport].Signature(), animationSignature),
						  GameInterface.SelectedContentOwner().Id()
					  ),
					  Renderer.ResourceRevision()
				  )
				: 0;
		engine::render::ScenePresentationSignatures scenePresentationSignatures;
		{
			ENGINE_PROFILE_CAT("presentation signature", engine::core::ProfileCategory::Render);
			scenePresentationSignatures = engine::render::ScenePresentationSignaturesOf(
				view,
				engine::render::ScenePresentationState{
					.Lighting = visualLighting,
					.Animation = animationSignature,
					.Resources =
						engine::scene::MixSignature(VisualResourceRevision, Renderer.ResourceRevision()),
					.SurfaceBounces = visualSurfaceBounces,
					.SurfaceLimit = visualSurfaceLimit,
					.PostProcess = LastPostProcessShader,
					.Untextured = ShowColliders && ColliderHideTextures,
					.Wireframe = Renderer.Wireframe(),
					.LastBesideRows = &ViewportSignedBesideRows[viewport],
				}
			);
		}
		const engine::render::PresentationSignatures presentationSignatures{
			.Scene = scenePresentationSignatures,
			.GameInterface = gameInterfaceSignature,
			.HostInterface = engine::scene::MixSignature(Interface.Signature(), Renderer.ResourceRevision()),
			.Viewport = engine::render::ViewportPresentationSignature(target.Width, target.Height),
		};
		engine::render::PresentationDamage damage;
		{
			ENGINE_PROFILE_CAT("viewport damage check", engine::core::ProfileCategory::Render);
			damage = ViewportPresentations[viewport].Inspect(presentationSignatures);
		}
		const bool particleLayerPresent = !view.Particles.empty() || view.GpuParticles.has_value();
		const bool ribbonLayerPresent = !view.RibbonRuns.empty();
		const uint64_t particleVisibilitySignature = engine::render::ParticleVisibilitySignature(view);
		auto &particleVisibility = ViewportParticleVisibility[viewport];
		particleVisibility.Refine(
			damage,
			particleLayerPresent,
			ribbonLayerPresent,
			engine::render::RibbonsFollowClock(view),
			particleVisibilitySignature
		);
		const bool weatherWorkPending = Renderer.HasPendingWeatherWork(view.World);
		const bool waterMoving = engine::render::WaterMoving(
			Renderer, view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName, viewport
		);
		damage.Environment = damage.Environment || weatherWorkPending || waterMoving;
		damage.Scene = damage.Scene || weatherWorkPending || waterMoving;
		damage.GameInterface = damage.GameInterface || interfaceParticlesMoved;
		damage.Overlay = Overlay.IsDirty();
		const engine::render::PresentationCacheApplicability cacheApplicability{
			.Objects = !view.Instances.empty() || view.Grid.Enabled,
			.Particles = particleLayerPresent || ribbonLayerPresent,
			.Environment = engine::render::EnvironmentLayerPresent(visualLighting),
			.Portals = view.EyeImageKey.IsValid() || !view.Surfaces.empty(),
			.GameInterface = gameInterfacePresent,
			.HostInterface = true,
			.ViewportGeometry = drawingWorld && target.IsValid(),
			.ViewportOverlay = drawingWorld && target.IsValid(),
		};
		const bool diagnosticFrame =
			Settings.Headless || Settings.MaximumFrames >= 0 || !Settings.Capture.empty();
		const bool graphSourceChanged = !LastGraphViewport.has_value() || *LastGraphViewport != viewport ||
										LastGraphRenderGeneration != Renderer.RenderGeneration();
		if (graphSourceChanged && damage.SceneImage()) {
			// The graph's images hold what was drawn last, and Studio draws one panel per
			// render call. A part of this panel's picture cannot be laid over the prior
			// panel's, so all of it is drawn. Host chrome alone writes no such image, and
			// counting it here would have two still panels redraw each other for ever.
			damage.Scene = true;
			damage.GameInterface = true;
		}
		if (diagnosticFrame) {
			damage.Scene = true;
			damage.GameInterface = true;
			damage.HostInterface = true;
		}
		if (screenshotFrame) {
			damage.Scene = true;
			damage.GameInterface = true;
			damage.HostInterface = true;
			damage.Viewport = true;
		}
		view.Damage = damage;
		const bool visualChanged = damage.Any();
		const bool particleDeviceStep = particleLayerPresent && visualSeconds > 0.0f;
		if (!visualChanged) {
			// Reusing retained images is a cache decision even when it avoids a
			// renderer call. Collection never depends on which diagnostic page is
			// visible.
			ViewportPresentations[viewport].CacheProfile().Record(damage, true, false, cacheApplicability);
			if (!particleDeviceStep) return;
		}
		{
			ENGINE_PROFILE_CAT("render frame", engine::core::ProfileCategory::Render);
			if (screenshotFrame) {
				ScreenshotViewport.reset();
				// A panel already at this size has no other shape to keep.
				const engine::render::SceneExtent image =
					engine::render::SceneTextureExtent(Renderer, viewport);
				if (image.DrawnWidth > 0 && image.DrawnHeight > 0 &&
					(image.DrawnWidth != target.Width || image.DrawnHeight != target.Height)) {
					ScreenshotImageViewport = viewport;
					ScreenshotPriorImage = glm::uvec2{image.DrawnWidth, image.DrawnHeight};
					ScreenshotImageShown = false;
				}
				ScreenshotToken = engine::render::RequestSceneCapture(
					Renderer, engine::render::SceneCaptureRequest{.ViewSlot = view.Slot}
				);
				if (ScreenshotToken == 0)
					Say("screenshot refused: no capture slot free", LogLevel::Error);
				else
					ScreenshotToastViewport = viewport;
			}
			// **A stereo headset is two views in one submission.** World-scoped
			// work is shared between views of one world, so the second eye costs
			// its raster and not a second scene. The right eye goes first into its
			// own target; the left is this panel's slot and last, so the interface
			// and overlay land on the picture the panel picks and lays out against.
			const bool stereoFrame = device.StereoActive() && device.RightEye.IsValid() && !screenshotFrame;
			if (stereoFrame) {
				const EyePair eyes = EyeFrames(view.CameraFrame, device.Headset.EyeSeparation);
				std::array<engine::render::View, 2> eyeViews{view, view};
				eyeViews[0].CameraFrame = eyes.Right;
				eyeViews[0].Target = &device.RightEye;
				eyeViews[0].Slot = RightEyeSlot(viewport);
				eyeViews[1].CameraFrame = eyes.Left;
				LastFrame = Renderer.Render(
					std::span<const engine::render::View>(eyeViews),
					Overlay,
					gameInterfacePresent ? &GameInterface : nullptr,
					true,
					&Interface
				);
			} else {
				LastFrame = Renderer.Render(
					std::span<const engine::render::View>(&view, 1),
					Overlay,
					gameInterfacePresent ? &GameInterface : nullptr,
					true,
					&Interface
				);
			}
		}
		if (ViewportResults.size() <= viewport) {
			ViewportResults.resize(viewport + 1);
		}
		const uint64_t retainedTriangles =
			UpdateSceneTriangleCount(ViewportResults[viewport].Triangles, LastFrame, damage.Scene);
		ViewportResults[viewport] = LastFrame;
		ViewportResults[viewport].Triangles = retainedTriangles;
		// A frame that drew no scene left the images as they were, whosever they are.
		if (LastFrame.Submitted && (damage.Scene || !graphSourceChanged)) {
			LastGraphViewport = viewport;
			LastGraphRenderGeneration = Renderer.RenderGeneration();
		}
		if ((LastFrame.Presented || Settings.Headless) && visualChanged) {
			ViewportPresentations[viewport].CacheProfile().Record(
				damage, true, LastFrame.SurfaceCapturePlanWrite, cacheApplicability
			);
			ViewportPresentations[viewport].Commit(presentationSignatures);
			if (damage.Scene) {
				particleVisibility.Commit(particleVisibilitySignature, LastFrame.ParticlesDrawn > 0);
			}
		}
		{
			ENGINE_PROFILE_CAT("frame result", engine::core::ProfileCategory::Render);
			// One panel per world feeds the render pipeline previews. Two panels
			// showing the same world both render it, and handing the previews to
			// whichever drew last would flip them between two sizes and two copies
			// every frame. The held panel keeps it while it still shows the world;
			// the focused panel may take it over.
			if (shown.IsValid()) {
				const auto [held, added] = RenderPipelineRenderedSlots.try_emplace(shown.Index, viewport);
				if (!added && held->second != viewport) {
					const bool stillShown =
						ViewportOpen(held->second) && ViewportWorld(held->second) == shown;
					if (!stillShown || (FocusedViewport == viewport && FocusedViewport != held->second)) {
						held->second = viewport;
					}
				}
			}

			// **Presented, or simply drawn when there is nowhere to present.**
			// A headless renderer never presents by design, so counting presents
			// would leave `--frames` unreachable and the run would never end - which
			// is the one failure mode a build server cannot recover from.
			if (LastFrame.Presented || Settings.Headless) {
				FramesDrawn++;
			}

			// **After the frame rather than before it**, so the capture is of a
			// frame that has a scene texture - the first frame has none, because the
			// viewport panel only learns its size once it has been laid out.
			//
			if (!Settings.Capture.empty() && FramesDrawn == CaptureAtFrame()) {
				// **Named by viewport, or the wrong scene is photographed.** With
				// two panels the request made here is consumed by the *next*
				// `Render`, which is the other panel - so `--capture-world` moved
				// `Active` correctly and the picture came out of whichever panel
				// happened to be next. Finding the panel showing the wanted world
				// makes the renderer wait for its turn.
				size_t slot = engine::render::Renderer::ANY_VIEWPORT;

				if (!Settings.CaptureWorld.empty()) {
					const WorldId wanted = Universe->Find(Name(Settings.CaptureWorld));
					for (size_t index = 0; wanted.IsValid() && index <= Extras.size(); index++) {
						if (ViewportWorld(index) == wanted) {
							slot = index;
							break;
						}
					}
					if (slot == engine::render::Renderer::ANY_VIEWPORT) {
						ENGINE_WARN(
							"capture: no panel shows a world called '{}' - capturing the next one drawn",
							Settings.CaptureWorld
						);
					}
				}

				engine::render::RequestSceneCapture(Renderer, Settings.Capture, slot);
				PendingSceneCaptureViewport = slot;
			}
			if (PendingSceneCaptureViewport.has_value() && !engine::render::CapturePending(Renderer)) {
				PendingSceneCaptureViewport.reset();
			}
		}
	}

	int64_t Editor::CaptureAtFrame() const {
		// The frame before the last, so the capture is requested on one frame
		// and written by the next - and the run still ends when it was told to.
		// With no budget, a handful of frames in: enough for the layout to
		// settle and the first scene to be presented.
		constexpr int64_t SETTLED = 4;
		return Settings.MaximumFrames > SETTLED ? Settings.MaximumFrames - 2 : SETTLED;
	}

	// --- selection ---------------------------------------------------------
	void Editor::EditThroughViewport(size_t index) {
		FocusedViewport = index;

		const WorldId shown = ViewportWorld(index);
		if (shown != SelectionWorld) {
			SelectionWorld = shown;
			ClearSelection();
		}
	}

	void Editor::RetargetEditingViewport(size_t index, WorldId world) {
		if (!world.IsValid()) {
			return;
		}

		if (ViewportState *extra = ExtraAt(index); extra != nullptr) {
			extra->World = world;
		} else {
			Active = world;
		}

		EditThroughViewport(index);
	}

	void Editor::Select(WorldId world, Entity instance, bool add) {
		if (ViewportWorld(FocusedViewport) != world) {
			RetargetEditingViewport(FocusedViewport, world);
		}

		ClearRootSelection();
		SelectionAnchor = instance;
		if (!add || world != SelectionWorld) {
			ReplaceSelection(world, {instance});
			return;
		}
		std::vector<Entity> next(static_cast<const std::vector<Entity> &>(Selection));
		const auto found = std::find(next.begin(), next.end(), instance);
		if (found != next.end()) {
			next.erase(found);
		} else {
			next.push_back(instance);
		}
		ReplaceSelection(world, std::move(next));
	}

	void Editor::ReplaceSelection(WorldId world, std::vector<Entity> instances) {
		if (SelectionWorld == world && Selection == instances) return;
		SelectionWorld = world;
		Selection = std::move(instances);
	}

	void Editor::ReplaceSelection(WorldId world, std::initializer_list<Entity> instances) {
		if (SelectionWorld == world && Selection.size() == instances.size() &&
			std::equal(Selection.begin(), Selection.end(), instances.begin()))
			return;
		Selection = instances;
		SelectionWorld = world;
	}

	void Editor::ClearRootSelection() {
		UniverseSelected = false;
		SelectedWorldRow = {};
	}

	void Editor::ApplyWorldSettings(WorldId world, const engine::world::WorldSettings &settings) {
		if (Universe->Reconfigure(world, settings) != engine::world::WorldStatus::Ok) {
			return;
		}

		// **The push `Universe::Reconfigure` cannot make.** See the declaration:
		// the rate is a world's property and the clock is a store resource one
		// tier system above, so the host is what joins them - which is this
		// editor, exactly as it is in `PrepareWorldIn`.
		Universe->Enter(world, [&settings](Store &store) {
			engine::physics::SetPhysicsTickRate(store, settings.PhysicsTickRate);
			engine::script::SetScriptTickRate(store, settings.ScriptTickRate);
		});

		MarkModified();
	}

	void Editor::ClearSelection() {
		ClearRootSelection();
		Selection.clear();

		// The anchor goes with it. `SelectRange` already falls back to a plain
		// click for an anchor it cannot find a row for, so a stale one is not a
		// fault - but an author whose next shift-click measures from a row they
		// deselected two minutes ago has no way to know why.
		SelectionAnchor = NULL_ENTITY;
	}

	bool Editor::IsSelected(Entity instance) const {
		return std::find(Selection.begin(), Selection.end(), instance) != Selection.end();
	}

	void Editor::UndoEdit() {
		if (Commands == nullptr || !Commands->CanUndo()) {
			return;
		}

		// Read before the call, because a successful undo pops it.
		const std::string what(Commands->NextUndo());

		TrackScriptTabs();
		if (!Commands->Undo([this] { RebindScriptTabs(); })) {
			Say("nothing to undo - '" + what + "' is gone", engine::core::LogLevel::Warning);
			return;
		}

		// See the declaration: a handle the undo replaced is either dead or
		// about to name something else.
		ClearSelection();
		MarkModified();
		Say("undid " + what);
	}

	void Editor::RedoEdit() {
		if (Commands == nullptr || !Commands->CanRedo()) {
			return;
		}

		const std::string what(Commands->NextRedo());

		TrackScriptTabs();
		if (!Commands->Redo([this] { RebindScriptTabs(); })) {
			Say("nothing to redo - '" + what + "' is gone", engine::core::LogLevel::Warning);
			return;
		}

		ClearSelection();
		MarkModified();
		Say("redid " + what);
	}

	// --- the game ----------------------------------------------------------

	void Editor::PrepareWorld(Store &store, Scheduler &systems) {
		// The client's half. A world with no draw list renders as an empty
		// frame, which reads as a broken renderer rather than as a missing
		// system.
		client::InstallPresentation(store, systems, 256);

		// **The fixtures, on every world this program makes.** A world with no
		// `Workspace` is one where `game:GetService` fails and where an author
		// has nowhere obvious to put a part - and the one place that would be
		// discovered is a script that already ran.
		//
		// Idempotent, which is what lets it run on every file whatever its age:
		// a game saved before services existed has none and gets them here, one
		// saved after gets nothing back. Branching on the file's format version
		// instead would be a version test that has to stay right forever.
		engine::scene::InstallServices(store);

		// **And `gui`'s, which is a second call because it has to be.** `scene`
		// may not link `gui`, so `GuiService` cannot come from the line above and
		// a host calls both. `D00117` recorded this line as owed: without it a
		// world the editor made had no `GuiService`, `gui::Focus` refused every
		// press, and clicking a `TextBox` in a viewport took no focus - the same
		// symptom `examples::LoadScene` closed for every `--script` world.
		engine::gui::InstallGuiServices(store);

		// The engine's default player scripts, into a world that has no
		// `PlayerModule` of its own. Idempotent and a no-op in a replica.
		(void)engine::script::InstallDefaultPlayerScripts(store);

		// **Physics, which nothing in this repository was running.** `D00039`:
		// the module was complete, tested, benchmarked and connected to nothing
		// - `RegisterPhysicsSystems` was called from its own suites and nowhere
		// else, so integrate, broad phase, narrow phase and solver had never run
		// against a real scene.
		//
		// **It costs an anchored world nothing**, which is why this can be on
		// for every world rather than a per-world switch nobody would find. An
		// anchored part carries no rigid body at all - `scene::Part` says so -
		// so a scene of anchored geometry integrates nothing and solves nothing,
		// and every example this repository ships is anchored throughout.
		//
		// The cell size is measured rather than authored: `PreparePhysicsWorld`
		// with no size means "measure it", and the register is explicit that
		// every constant should be re-measured against whichever world gains a
		// tick rather than tuned now against a synthetic slab.
		engine::physics::PreparePhysicsWorld(store);
		engine::physics::RegisterPhysicsSystems(systems);
		engine::weather::RegisterWeatherClockSystem(systems);
		const auto files = std::make_shared<engine::world::CellSpill>();
		engine::scene::RegisterTerrainSystem(systems, files);
		engine::vegetation::RegisterVegetationSystem(systems, engine::vegetation::VegetationRole::Presented);
		engine::game::RegisterWeatherGroundSystem(systems);
		engine::game::RegisterPhysicalParticleSystem(systems);

		// **What a mesh collider resolves through**, and the studio needs it for
		// the same reason a server does: a `Collider` names its geometry with a
		// string, and a world with no table behind that name falls back to the
		// part's bound without saying so.
		//
		// The built-ins here because a `MeshPart` set to `Cube` is content that
		// never arrives; this session's own meshes in `PrepareWorldIn`, which is
		// the half that can see the editor.
		engine::game::RecordBuiltinCollisionShapes(store);

		// **And the weight, which is a separate feature and was the other half
		// of why nothing fell.** `physics` deliberately has no gravity - a
		// top-down game should not have to switch one off - so wiring the
		// pipeline alone would have integrated every body at zero acceleration
		// for ever. `scene::Gravity` is the rule and this is the host applying
		// it, which is exactly the arrangement the physics suites describe.
		engine::scene::PrepareGravity(store);
		engine::scene::RegisterGravitySystem(systems);
		engine::scene::RegisterFallHeightSystem(systems);
		engine::water::RegisterWaterSystem(systems);
		// The studio both simulates and draws, so it presents.
		engine::deform::RegisterClothSystem(systems, true);
		engine::deform::RegisterSoftBodySystem(systems, true);
		engine::deform::RegisterStrandSystem(systems, true);
		engine::scene::RegisterBoneControllerSystem(systems);

		// **The studio is an authority too**, which is what makes this the right
		// place rather than a server-only concern: a world here is played, not
		// replicated in. A body handed to a player who then leaves would
		// otherwise be owned by a dead entity for the rest of the session.
		engine::scene::RegisterOwnershipSystem(systems);
		engine::scene::RegisterCellSimulationSystem(systems, {.Viewed = true, .Spill = files});

		// **The teleport admitter is not registered here, and that is the
		// correction.** It belongs to every world whether or not scripts run -
		// `script::RegisterTeleportAdmission` carries the whole argument - and
		// `client::InstallPresentation` above already installs it, because the
		// studio and the standalone client share that call. Adding it a second
		// time here is what made every arrival admit twice: `ecs::Scheduler`
		// does not dedupe by name, so two copies of the system both ran, and a
		// cross-world portal produced two players and two characters per
		// crossing - one adopted by the play link and one orphan nobody drives,
		// one more of them on every teleport.
		//
		// The admitter itself now takes what it admits out of the inbox, so a
		// third registration would cost a walk over an empty list rather than a
		// third person. This comment is here so the next person does not add one
		// back for the same good reason.

		// **And the characters, for the same reason the ownership reclaim is
		// here: the studio is an authority.** A world played in this process is
		// simulated in this process, so the ground query, the step and the pose
		// belong to it exactly as they belong to `mono.server`. Without them a
		// character spawned by a `PlayLink` would stand at its spawn point for
		// ever with a perfectly good move direction on it.
		//
		// **The input half is not here**, and that is the split
		// `physics/Characters.hpp` states: a keyboard belongs to whoever has
		// one, and in this editor that is a *viewport* rather than a world. See
		// `Editor::DrivePlayer`, which writes the client world's `InputState`
		// and lets `PlayLink::Step` read it.
		//
		// **And the call itself is not here either, because `InstallControls`
		// already made it.** Every world this editor builds goes through
		// `client::InstallPresentation`, which installs the input system and
		// then `physics::RegisterCharacterSystems` beside it; a second call here
		// registered the whole chain twice, so `character.link`,
		// `character.control` and `character.pose` each ran
		// twice per tick against the same rows. It was not what stopped a
		// character walking, but it doubled the ground query and the step for
		// every character in the editor, and a live `profile_frame` listing the
		// same system name twice under one phase is how it was found.
	}

	void Editor::PrepareWorldIn(WorldId id) {
		ENGINE_PROFILE_CAT("prepare world", engine::core::ProfileCategory::ECS);
		// Read outside the borrow, because the settings belong to the universe
		// and the store being prepared cannot answer for them.
		const double physicsTickRate = Universe->SettingsOf(id).PhysicsTickRate;
		const double scriptTickRate = Universe->SettingsOf(id).ScriptTickRate;
		uint64_t portalIncarnation = 0;
		Universe->Enter(id, [&](const Store &store) {
			portalIncarnation = engine::script::PortalTransferIncarnation(store);
		});
		if (portalIncarnation == 0) {
			// Host setup supplies entropy once. Snapshots retain this token, while
			// a recreated world receives a new one even when its name/index is reused.
			const auto session = network::SessionId::Draw();
			engine::core::ByteReader bytes(session.Value);
			portalIncarnation = bytes.ReadUInt64();
			if (portalIncarnation == 0) {
				Say("could not assign a portal world incarnation", LogLevel::Error);
			}
		}

		Universe->Enter(
			id, [this, physicsTickRate, scriptTickRate, portalIncarnation](Store &store, Scheduler &systems) {
				PrepareWorld(store, systems);
				if (portalIncarnation != 0 &&
					!engine::script::ConfigurePortalTransfers(store, portalIncarnation)) {
					ENGINE_ERROR("could not configure portal transfers for '{}'", store.Name());
				}

				// After `PrepareWorld`, because that is what gives the world the
				// clock this writes to.
				engine::physics::SetPhysicsTickRate(store, physicsTickRate);
				engine::script::SetScriptTickRate(store, scriptTickRate);

				ApplyKnownContentFacts(store);
			}
		);
		HandSourceRoot(id, id);
	}

	void Editor::HandSourceRoot(WorldId from, WorldId to) {
		if (Universe == nullptr) return;
		const std::string fromName(Universe->NameOf(from).Text());
		Universe->Enter(from, [&](const Store &store) {
			if (const auto *root = store.Resource<engine::script::SourceRoot>();
				root && !root->Directory.empty())
				SourceRoots[fromName] = root->Directory;
		});
		const auto known = SourceRoots.find(fromName);
		if (known == SourceRoots.end()) return;
		const std::string directory = known->second;
		Universe->Enter(to, [&](Store &store) { store.SetResource(engine::script::SourceRoot{directory}); });
	}

	void Editor::ApplyKnownContentFacts(Store &store) const {
		// Content arrives while worlds are open, but worlds can be loaded,
		// restored, or created for a Play client afterwards. Keep the renderer's
		// pixels and each world's runtime facts in the same session state.
		engine::game::MergeCollisionShapes(store, ContentShapes);
		engine::scene::MergePlanetMaps(store, State->ContentPlanetMaps);
		for (const auto &[name, mesh] : ContentMeshFacts) {
			engine::script::RecordMeshFacts(store, engine::core::Name::FromId(name), mesh);
		}
		for (const auto &[name, animation] : ContentAnimationFacts) {
			(void)engine::render::RecordAnimation(store, engine::core::Name::FromId(name), animation);
		}
		for (const auto &[name, facts] : ContentTextureFacts) {
			(void)engine::scene::RecordTexture(store, engine::core::Name::FromId(name), facts);
		}
	}

	bool
	Editor::PrepareDataFactoryWorld(engine::world::Universe &universe, WorldId world, std::string &detail) {
		if (!world.IsValid()) {
			detail = "Studio could not identify the factory world";
			return false;
		}
		const engine::world::WorldSettings settings = universe.SettingsOf(world);
		bool prepared = false;
		if (universe.Enter(
				world,
				[&prepared, &settings](Store &store, Scheduler &systems) {
					engine::physics::RegisterPhysicsComponents();
					engine::water::RegisterWaterTypes();
					std::optional<engine::physics::PhysicsClock> physics;
					if (const auto *clock = engine::physics::PhysicsClockOf(store)) physics = *clock;
					engine::script::RegisterScriptComponents();
					std::optional<engine::script::ScriptClock> script;
					if (const auto *clock = store.Resource<engine::script::ScriptClock>()) script = *clock;
					PrepareWorld(store, systems);
					if (physics)
						store.SetResource(*physics);
					else
						engine::physics::SetPhysicsTickRate(store, settings.PhysicsTickRate);
					if (script)
						store.SetResource(*script);
					else
						engine::script::SetScriptTickRate(store, settings.ScriptTickRate);
					prepared = true;
				}
			) != WorldStatus::Ok ||
			!prepared) {
			detail = "Studio could not prepare the factory world";
			return false;
		}
		return true;
	}

	bool Editor::StartDataFactoryHost() {
		struct ScriptBinding {
			uint64_t TabIdentity = 0;
			Name WorldName;
			Entity Instance = NULL_ENTITY;
			uint64_t StoreIdentity = 0;
		};
		auto bindings = std::make_shared<std::vector<ScriptBinding>>();
		auto retainedWorlds = std::make_shared<std::vector<WorldId>>();
		auto historyRemap = std::make_shared<std::optional<CommandLog::PreparedWorldRemap>>();
		auto retiringWorld = std::make_shared<WorldId>();
		auto replacingWorld = std::make_shared<WorldId>();
		// The store a factory swap replaces; its editable upload scopes die with it.
		auto replacingIdentity = std::make_shared<uint64_t>(0);
		using PluginContext = std::pair<Name, PluginRunTarget>;
		auto pluginContexts = std::make_shared<std::vector<PluginContext>>();
		struct RetirePlugins {
			WorldId Active;
			WorldId World;
			Name WorldName;
			uint64_t Identity = 0;
			std::vector<PluginRunTarget> Targets;
			bool CommandStopped = false;
			bool Stopped = false;
		};
		auto retirePlugins = std::make_shared<RetirePlugins>();
		const auto stagePluginContexts = [this, pluginContexts](engine::world::Universe &candidate) {
			std::vector<PluginContext> staged;
			staged.reserve(PlaytestPluginSets.size());
			for (const auto &set : PlaytestPluginSets) {
				const Name name = Universe->NameOf(set->World);
				const WorldId projected = candidate.Find(name);
				if (name.IsValid() && !candidate.IsRetained(projected))
					staged.emplace_back(name, set->Target);
			}
			*pluginContexts = std::move(staged);
		};
		const auto restorePluginContexts = [this, pluginContexts] {
			for (const auto &[name, target] : *pluginContexts) {
				const WorldId world = Universe->Find(name);
				if (world.IsValid()) StartPlaytestPlugins(world, target);
			}
			pluginContexts->clear();
		};
		const auto stageScriptTabs = [this, bindings](engine::world::Universe &candidate) {
			std::vector<ScriptBinding> staged(Scripts.size());
			for (size_t index = 0; index < Scripts.size(); ++index) {
				OpenScript &tab = Scripts[index];
				if (tab.FactoryTabIdentity == 0) tab.FactoryTabIdentity = AllocateFactoryTabIdentity();
				staged[index].TabIdentity = tab.FactoryTabIdentity;
				if (!tab.World.IsValid() || tab.Instance == NULL_ENTITY) continue;
				bool live = false;
				Universe->Enter(tab.World, [&](const Store &store) { live = store.Alive(tab.Instance); });
				if (!live) continue;
				const Name name = Universe->NameOf(tab.World);
				const WorldId world = candidate.Find(name);
				if (!world.IsValid()) continue;
				if (candidate.IsRetained(world)) {
					staged[index] = ScriptBinding{
						tab.FactoryTabIdentity, name, tab.Instance, candidate.ProjectedStoreIdentity(world)
					};
					continue;
				}
				candidate.Enter(world, [&](const Store &store) {
					if (store.Alive(tab.Instance))
						staged[index] =
							ScriptBinding{tab.FactoryTabIdentity, name, tab.Instance, store.Identity()};
				});
			}
			*bindings = std::move(staged);
		};
		const auto applyScriptTabs = [this, bindings, retainedWorlds] {
			for (OpenScript &tab : Scripts) {
				WorldId world;
				Entity instance = NULL_ENTITY;
				const auto found =
					std::find_if(bindings->begin(), bindings->end(), [&](const ScriptBinding &binding) {
						return binding.TabIdentity == tab.FactoryTabIdentity && tab.FactoryTabIdentity != 0;
					});
				if (found != bindings->end()) {
					const ScriptBinding &binding = *found;
					world = Universe->Find(binding.WorldName);
					if (world.IsValid()) {
						Universe->Enter(world, [&](const Store &store) {
							if (store.Identity() == binding.StoreIdentity && store.Alive(binding.Instance))
								instance = binding.Instance;
						});
					}
				} else if (std::find(retainedWorlds->begin(), retainedWorlds->end(), tab.World) !=
						   retainedWorlds->end()) {
					world = tab.World;
					Universe->Enter(world, [&](const Store &store) {
						if (store.Alive(tab.Instance)) instance = tab.Instance;
					});
				}
				tab.World = instance == NULL_ENTITY ? WorldId{} : world;
				tab.Instance = instance;
			}
		};
		const auto commitHistoryRemap = [this, historyRemap] {
			if (Commands != nullptr && *historyRemap) Commands->CommitWorldRemap(std::move(**historyRemap));
			historyRemap->reset();
		};
		const auto isRetained = [retainedWorlds](WorldId world) {
			return std::find(retainedWorlds->begin(), retainedWorlds->end(), world) != retainedWorlds->end();
		};
		const auto discardWorldRuns = [this](WorldId world) {
			std::erase_if(PendingRuns, [world](const auto &action) {
				return !action.All && action.World == world;
			});
			std::erase_if(ReadyRuns, [world](const auto &action) {
				return !action.All && action.World == world;
			});
		};
		const auto rebindWorldRuns = [this, replacingWorld](WorldId world) {
			const WorldId previous = *replacingWorld;
			const auto rebind = [previous, world](auto &actions) {
				// A mode request targets the logical world and survives its replacement.
				// Client requests name a runtime identity, which does not survive it.
				std::erase_if(actions, [previous, world](const auto &action) {
					if (action.All) return false;
					if (previous.IsValid() && action.World == previous)
						return action.Client != PendingClientAction::None;
					return action.World == world;
				});
				if (!previous.IsValid()) return;
				for (auto &action : actions)
					if (!action.All && action.World == previous) action.World = world;
			};
			rebind(PendingRuns);
			rebind(ReadyRuns);
			*replacingWorld = {};
		};
		const auto finishReplacement = [this,
										commitHistoryRemap,
										applyScriptTabs,
										restorePluginContexts,
										isRetained,
										rebindWorldRuns,
										replacingIdentity](WorldId world) {
			const bool keepActive = isRetained(Active);
			commitHistoryRemap();
			applyScriptTabs();
			ForgetWorldEditingState(world);
			rebindWorldRuns(world);
			ReleaseWorldPresentation(world);
			ForgetEditableUploads(*replacingIdentity);
			*replacingIdentity = 0;
			StopPlaytestPlugins(world);
			if (CommandWorld == world) {
				CommandHost.Vm.reset();
				CommandHost.Surface.reset();
				CommandWorld = {};
			}
			if (!keepActive) {
				Active = world;
				if (!isRetained(SelectionWorld)) {
					SelectionWorld = world;
					ClearSelection();
				}
				LoadPlugins(true);
			}
			restorePluginContexts();
		};
		FactoryHost = std::make_unique<DataFactoryHost>();
		std::string detail;
		const bool started = FactoryHost->Start(
			*Universe,
			DataFactoryHostCallbacks{
				.RetainUnaffectedWorlds = true,
				.SafePoint = [this] { return !WorldLifecycleBlocked(); },
				.CandidatePrepare =
					[this, retainedWorlds, historyRemap, stageScriptTabs, stagePluginContexts](
						engine::world::Universe &candidate, std::string &detail
					) {
						historyRemap->reset();
						retainedWorlds->clear();
						if (WorldLifecycleBlocked()) {
							detail = "Studio cannot replace worlds during an active callback";
							return false;
						}
						for (const WorldId world : Universe->Worlds()) {
							const WorldId projected = candidate.Find(Universe->NameOf(world));
							if (projected.IsValid() && candidate.IsRetained(projected))
								retainedWorlds->push_back(world);
						}
						for (const WorldRun &run : Runs) {
							if (std::find(retainedWorlds->begin(), retainedWorlds->end(), run.World) ==
								retainedWorlds->end()) {
								detail = "Studio cannot replace a world while its play "
										 "session is running";
								return false;
							}
							for (const auto &link : run.Links) {
								if (!link || !link->IsRunning()) continue;
								if (std::find(
										retainedWorlds->begin(), retainedWorlds->end(), link->ReplicaWorld()
									) == retainedWorlds->end() ||
									std::find(
										retainedWorlds->begin(), retainedWorlds->end(), link->AuthorityWorld()
									) == retainedWorlds->end()) {
									detail = "Studio cannot replace a world used by a play "
											 "session";
									return false;
								}
							}
						}
						for (const WorldId world : Universe->Worlds()) {
							if (std::find(retainedWorlds->begin(), retainedWorlds->end(), world) ==
								retainedWorlds->end())
								RetireWorldGuiInput(world);
						}
						if (!PrepareGizmoCandidate(candidate, detail) ||
							!PrepareSurfaceCandidate(candidate, detail) ||
							!PrepareGuiCandidate(candidate, detail))
							return false;
						stageScriptTabs(candidate);
						stagePluginContexts(candidate);
						return true;
					},
				.CandidateFinal =
					[this, historyRemap, replacingWorld, replacingIdentity](
						engine::world::Universe &candidate,
						Name affected,
						engine::world::DataFactoryCandidateFinalOperation operation,
						std::string &detail
					) {
						*replacingWorld = Universe->Find(affected);
						*replacingIdentity = 0;
						if (replacingWorld->IsValid())
							(void)Universe->Enter(*replacingWorld, [&](Store &store) {
								*replacingIdentity = store.Identity();
							});
						if (operation != engine::world::DataFactoryCandidateFinalOperation::Create &&
							replacingWorld->IsValid())
							RetireWorldGuiInput(*replacingWorld);
						if (Commands == nullptr) return true;
						auto prepared = Commands->PrepareWorldRemap(
							candidate,
							affected,
							operation != engine::world::DataFactoryCandidateFinalOperation::Create
						);
						if (!prepared) {
							detail = "Studio could not prepare factory history";
							return false;
						}
						*historyRemap = std::move(prepared);
						return true;
					},
				.LifecycleAbort =
					[this, historyRemap, retirePlugins, retiringWorld](
						engine::world::Universe &universe, WorldId world
					) {
						historyRemap->reset();
						if (!retirePlugins->Stopped || retirePlugins->World != world) return;
						bool same = false;
						universe.Enter(world, [&](const Store &store) {
							same = store.Identity() == retirePlugins->Identity;
						});
						if (same) {
							Active = retirePlugins->Active;
							if (Active == world) LoadPlugins();
							for (const auto target : retirePlugins->Targets)
								StartPlaytestPlugins(world, target);
							if (retirePlugins->CommandStopped) {
								universe.Enter(world, [&](Store &store) {
									(void)EnsureCommandRuntime(store, world);
								});
							}
						}
						*retirePlugins = {};
						*retiringWorld = {};
					},
				.Lifecycle =
					[this,
					 historyRemap,
					 commitHistoryRemap,
					 finishReplacement,
					 retiringWorld,
					 retirePlugins,
					 discardWorldRuns](
						engine::world::DataFactoryWorldOperation operation,
						engine::world::Universe &universe,
						WorldId world,
						bool committed,
						std::string &failure
					) {
						if (committed) {
							if (operation == engine::world::DataFactoryWorldOperation::Retire) {
								commitHistoryRemap();
								ReleaseWorldResidency(*retiringWorld);
								ForgetWorldViewportCameras(*retiringWorld);
								discardWorldRuns(*retiringWorld);
								Renderer.ForgetWorld(retiringWorld->Index, retirePlugins->WorldName);
								Renderer.DropContentOwner(retirePlugins->WorldName);
								if (Active == *retiringWorld) Active = {};
								for (OpenScript &tab : Scripts) {
									if (tab.World != *retiringWorld) continue;
									tab.World = {};
									tab.Instance = NULL_ENTITY;
								}
								if (RenamingWorld == *retiringWorld) {
									RenamingWorld = {};
									AskingRenameWorld = false;
								}
								if (PendingRenameWorld == *retiringWorld) {
									PendingRenameWorld = {};
									PendingRenameTo.clear();
								}
								*retiringWorld = {};
								*retirePlugins = {};
							}
							if (operation != engine::world::DataFactoryWorldOperation::Retire) {
								finishReplacement(world);
							}
							return true;
						}
						if (operation == engine::world::DataFactoryWorldOperation::Retire) {
							if (WorldLifecycleBlocked()) {
								failure = "Studio cannot retire a world during an active "
										  "callback";
								return false;
							}
							if (RunOf(world) != nullptr) {
								failure = "Studio cannot retire a world while its play "
										  "session is running";
								return false;
							}
							RetireWorldGuiInput(world);
							if (engine::render::CapturePending(Renderer) || !ControlScreenshots.empty()) {
								failure = "Studio must drain pending captures before "
										  "factory retirement";
								return false;
							}
							RetirePlugins staged;
							staged.Active = Active;
							staged.World = world;
							staged.WorldName = universe.NameOf(world);
							universe.Enter(world, [&](const Store &store) {
								staged.Identity = store.Identity();
							});
							for (const auto &set : PlaytestPluginSets)
								if (set->World == world) staged.Targets.push_back(set->Target);
							staged.Stopped = true;
							staged.CommandStopped = CommandWorld == world && CommandHost.Vm != nullptr;
							*retirePlugins = std::move(staged);
							StopPlaytestPlugins(world);
							if (CommandWorld == world) {
								CommandHost.Vm.reset();
								CommandHost.Surface.reset();
								CommandWorld = {};
							}
							DetachStudioPlugins(world);
							if (Active == world) {
								PublishedSelection.clear();
								InvalidateToolbarLayout();
							}
							*retiringWorld = world;
							historyRemap->reset();
							if (Commands != nullptr) {
								auto prepared = Commands->PrepareRetiredWorldRemap(world);
								if (!prepared) {
									failure = "Studio could not prepare retirement history";
									return false;
								}
								*historyRemap = std::move(prepared);
							}
							return true;
						}
						return PrepareDataFactoryWorld(universe, world, failure);
					},
				.Pause =
					[this](
						WorldId world,
						engine::world::DataFactoryPauseScope scope,
						bool paused,
						std::string &failure
					) {
						if (!world.IsValid()) {
							failure = "Studio does not own this factory world";
							return false;
						}
						if (scope != engine::world::DataFactoryPauseScope::PhysicsOnly) return true;
						if (Universe->Enter(world, [paused](Store &store) {
								engine::physics::SetPhysicsPaused(store, paused);
							}) != WorldStatus::Ok) {
							failure = "Studio could not apply the factory physics pause";
							return false;
						}
						return true;
					},
				.Rehydrate = [this](
								 engine::world::Universe &universe, WorldId world, std::string &failure
							 ) { return PrepareDataFactoryWorld(universe, world, failure); },
				.PackageDependencies =
					[this, finishReplacement](
						engine::world::Universe &universe, engine::world::DataFactorySession &session
					) {
						return engine::script::DataScriptPackageTransactionDependencies{
							.Universe = universe,
							.Session = session,
							.RuntimeOf = [this](WorldId world) -> engine::script::Runtime * {
								const WorldRun *const run = RunOf(world);
								return run == nullptr ? nullptr : run->Runtime.get();
							},
							.DiscardRuntime =
								[this](WorldId world) {
									StopPlaytestPlugins(world);
									if (CommandWorld == world) {
										CommandHost.Vm.reset();
										CommandHost.Surface.reset();
										CommandWorld = {};
									}
									DetachStudioPlugins(world);
								},
							.MakeRuntime =
								[](Store &store, const engine::script::RuntimeLimits &limits) {
									return engine::script::MakeRuntime(
										store, engine::script::Language::Luau, limits
									);
								},
							.RunPackage = engine::script::RunDataScriptPackage,
							.InstallSystems = [](Store &, engine::ecs::Scheduler &) {},
							.PrepareWorld =
								[this](engine::world::Universe &universe, WorldId world, std::string &error) {
									return PrepareDataFactoryWorld(universe, world, error);
								},
							.Preflight =
								[this](WorldId world, std::string &error) {
									if (RunOf(world) == nullptr) return true;
									error = "active_script_runtime_unsupported";
									return false;
								},
							.AfterSwap = [finishReplacement](WorldId world) { finishReplacement(world); },
							.Admit =
								[](std::string_view source, std::string_view entry, std::string &error) {
									return engine::script::CheckDataScriptPackageSource(
										engine::script::Language::Luau, source, entry, error
									);
								},
							.Role = {true, true, true},
							.Present = true
						};
					},
			},
			detail
		);
		if (!started) {
			FactoryHost.reset();
			ENGINE_ERROR("Studio data-factory host: {}", detail);
		}
		return started;
	}

	bool Editor::HasUnsavedChanges() const {
		if (Modified) return true;
		for (const OpenScript &script : Scripts) {
			if (script.Modified || script.External.Conflict) return true;
		}
		return false;
	}

	void Editor::RequestDestructiveAction(DestructiveAction action, std::filesystem::path path) {
		if (PendingDestructiveAction != DestructiveAction::None) return;
		bool externalReady = true;
		for (OpenScript &tab : Scripts)
			if (!RefreshExternalScript(tab, true)) externalReady = false;
		PendingDestructiveAction = action;
		PendingDestructivePath = std::move(path);
		if (externalReady && !HasUnsavedChanges()) ExecuteDestructiveAction();
	}

	void Editor::ExecuteDestructiveAction() {
		const DestructiveAction action = PendingDestructiveAction;
		const std::filesystem::path path = std::move(PendingDestructivePath);
		PendingDestructiveAction = DestructiveAction::None;
		PendingDestructivePath.clear();
		switch (action) {
		case DestructiveAction::NewGame:
			NewGame();
			break;
		case DestructiveAction::OpenGame:
			if (path.extension() == engine::game::UNIVERSE_EXTENSION)
				PrepareUniverseOpen(path);
			else
				BeginOpenGame(path);
			break;
		case DestructiveAction::Exit:
			Running = false;
			break;
		case DestructiveAction::None:
			break;
		}
	}

	void Editor::SaveThenExecuteDestructiveAction() {
		if (GamePath.empty()) {
			AfterSaveAction = PendingDestructiveAction;
			AfterSavePath = std::move(PendingDestructivePath);
			PendingDestructiveAction = DestructiveAction::None;
			PendingDestructivePath.clear();
			BeginSaveAs();
			return;
		}
		if (SaveGame(GamePath)) {
			ExecuteDestructiveAction();
		}
		// A failed save leaves the prompt up, with the reason in Output.
	}

	void Editor::ResumeAfterSave() {
		if (AfterSaveAction == DestructiveAction::None) {
			return;
		}
		PendingDestructiveAction = AfterSaveAction;
		PendingDestructivePath = std::move(AfterSavePath);
		AfterSaveAction = DestructiveAction::None;
		AfterSavePath.clear();
		ExecuteDestructiveAction();
	}

	void Editor::ResetWorldReferences() {
		if (Team != nullptr && Team->Edits() != nullptr) {
			Team->Leave(engine::core::Clock::Seconds());
			TeamStatus = "left team create";
		}
		FollowCamera = NULL_ENTITY;
		CameraMemory = {};
		PendingFrame.clear();
		// A place being built belongs to the game that was open. One being read does not.
		if (State->RobloxImport->Stage() >= RobloxImportStage::Build) CancelRobloxImport();
		PendingPick = {};
		PendingGuiEdit = {};
		GuiDragging = {};
		PendingCursor = {};
		BoxSelection = {};
		PendingInsert = {};
		PendingReparent = {};
		PendingRenameInstance = {};
		PendingRenameStartWorld = {};
		PendingRenameStart = NULL_ENTITY;
		PendingMove = {};
		PendingOpenScript = {};
		PendingRemoveWorld = {};
		PendingActivate = {};
		PendingRuns.clear();
		ReadyRuns.clear();
		PendingDuplicateWorld = {};
		PendingTeleport = {};
		PendingWorldState = {};
		PendingRenameWorld = {};
		PendingLookThrough = NULL_ENTITY;
		PendingLookThroughPrevious = NULL_ENTITY;
		PendingLookThroughWorld = {};
		PendingLookThroughTitle.clear();
		PendingLookThroughSet = false;
		PendingZoomWorld = {};
		PendingZoomTo = NULL_ENTITY;
		PendingDuplicate = {};
		PendingDelete = {};
		RenameInstanceWorld = {};
		Renaming = NULL_ENTITY;
		RenameFocus = false;
		RenamingWorld = {};
		AskingRenameWorld = false;
		for (ViewportState &viewport : Extras) {
			viewport.World = {};
			viewport.Follow = NULL_ENTITY;
			viewport.CameraMemory = {};
		}
		for (OverlaySlot &overlay : Overlays) {
			overlay.Presented = false;
			overlay.PresentedWorld = {};
		}
		for (ViewerCamera &viewer : Viewers)
			viewer = {};
		for (auto &router : GuiRouters)
			router.Forget();
		for (auto &router : AdornmentRouters)
			router.Forget();
		for (WorldId &world : GuiRouterWorlds)
			world = {};
		for (auto &list : GuiLists)
			list = {};
		for (auto &presentation : ViewportPresentations)
			presentation.Reset();
		for (auto &visibility : ViewportParticleVisibility)
			visibility = {};
	}

	void Editor::NewGame() {
		if (WorldLifecycleBlocked()) {
			Say("cannot start a new game during an editor callback", LogLevel::Warning);
			return;
		}
		RetireAllGuiInput();
		ResetWorldReferences();
		ReleaseProceduralPreview();
		ReleaseImageComposerPreview();
		EndAllRuns();
		StopAllPlaytestPlugins();

		// Plugin runtimes borrow a Store from the current universe. They must die
		// before the worlds below, then restart against the new active world.
		StudioPluginBindings.OnChanged({});
		Plugins.clear();
		UnloadPlugins(ScriptPlugins);
		StopCppPlugins(CppPlugins);
		ClearScriptTabs();
		ClearSelection();
		Trees.clear();
		if (Commands != nullptr) Commands->Clear();
		State->Planets.Forget({});

		for (const WorldId existing : Universe->Worlds()) {
			ReleaseWorldResidency(existing);
			Universe->Destroy(existing);
		}

		GameName = Name(DEFAULT_GAME);
		UniverseNameDraft = std::string(GameName.Text());
		GamePath.clear();
		UniverseFileSettings = {};
		DiffLoaded = false;
		SavedChangesFor.clear();
		Modified = false;
		RenderingProfiles.Clear();
		RenderingProfiles.Set(
			engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
			engine::graph::DefaultPbrDocument()
		);
		PipelineSelected.clear();

		const engine::world::UniverseSettings defaults;
		Universe->SetMode(defaults.Mode);
		Universe->SetMaximumCatchUpTicks(defaults.MaximumCatchUpTicks);
		Universe->SetBusBudgetPerTick(defaults.BusBudgetPerTick);
		Universe->SetChannelQueueLimit(defaults.ChannelQueueLimit);
		Universe->SetChannelsPerWorld(defaults.ChannelsPerWorld);
		InstanceCounts.clear();
		ExpandedWorlds.clear();

		// **The set is a preference now, and the reasoning moved with it.** This
		// used to be twenty `AddWorld`/`Enter` pairs written out here, each with
		// a paragraph saying why that world earned its place - which made the
		// set a property of this function and meant nobody could open with a
		// different one without editing it. `DefaultWorldCatalogue` is that same
		// list as a table, one row per world, the paragraphs kept as the note
		// beside each row, and Preferences is where the ticking happens. Every
		// row is off until somebody ticks it, so a fresh install opens the plain
		// place below; the demos are one click away in the menu.
		//
		// **No baseplate is laid in a ticked world**: its script lays its own
		// floor the moment it runs, and two coplanar surfaces is z-fighting.
		std::vector<WorldId> opened;
		std::vector<std::string_view> names;

		for (const DefaultWorldEntry &entry : DefaultWorldCatalogue()) {
			if (!DefaultWorldEnabled(entry.Key)) {
				continue;
			}

			const WorldId world = AddWorld(Name(std::string(entry.World)));
			if (!world.IsValid()) {
				continue;
			}

			Universe->Enter(world, [&entry, this](Store &store) {
				InstallExampleScript(store, entry.First, std::string(entry.World) + std::string("Scene"));
				if (!entry.Second.empty()) {
					// **The second script is a separate instance rather than
					// more lines in the first.** A pad naming another world only
					// works in a universe that has one, and the scene it stands
					// in is also hosted on its own by
					// `scripts/demos/run-local-server.sh`.
					InstallExampleScript(
						store, entry.Second, std::string(entry.World) + std::string("Extra")
					);
				}
			});

			opened.push_back(world);
			names.push_back(entry.World);
			ExpandWorldTree(world);

			// **Framed once it has built something**, for the reason
			// `FrameWorldContents` gives: a scene is not obliged to build at the
			// origin and `Magic.luau` does not.
			PendingFrame.push_back(world);
		}

		// **The default place: one world with a baseplate in it.** With no row
		// ticked a universe would have no world, and one with none cannot be
		// edited. A bare world draws as a black frame, which reads as a broken
		// renderer, so it gets the floor a Roblox place starts with. Not under
		// `--rojo`: that project is the whole content of the run and usually
		// brings its own baseplate.
		if (opened.empty()) {
			const WorldId only = AddWorld(Name(DEFAULT_WORLD));
			if (only.IsValid()) {
				if (Settings.RojoProject.empty()) {
					Universe->Enter(only, [](Store &store) { LayBaseplate(store); });
				}
				opened.push_back(only);
				names.push_back(DEFAULT_WORLD);
				ExpandWorldTree(only);
			}
		}

		if (opened.empty()) {
			Say("new game: no worlds could be created", LogLevel::Error);
			return;
		}

		Active = opened.front();
		SelectionWorld = Active;

		// **Explicit, though it is also the default.** A universe that had
		// loaded a game which set something else keeps that setting, and a
		// template with several worlds ticked is there to show them running
		// together. See `world::ExecutionMode`.
		Universe->SetMode(engine::world::ExecutionMode::WorldParallel);

		// Viewports are an editor layout choice, not a property of the new-place
		// template. `--viewports N` and New Viewport are the two explicit ways to
		// open more; the number of default worlds must not silently open panels.
		ShowViewport = true;

		// Enough frames to outlast a first-run layout rebuild. See
		// `FocusWorlds`.
		FocusWorlds = 4;

		std::string said = "new game: " + std::to_string(opened.size()) + " world(s) - ";
		for (size_t index = 0; index < names.size(); index++) {
			if (index > 0) {
				said += index + 1 == names.size() ? " and " : ", ";
			}
			said += std::string(names[index]);
		}
		said += " - ticking in parallel";
		Say(said);
		if (Running) {
			LoadPlugins();
		}
	}

	bool Editor::DefaultWorldEnabled(std::string_view key) const {
		// **The catalogue's own defaults until somebody has said otherwise**,
		// which is what `Preferences::DefaultWorldsChosen` distinguishes: a
		// config written before this preference existed has no array at all and
		// must not read as "every world off".
		if (!Prefs.DefaultWorldsChosen) {
			for (const DefaultWorldEntry &entry : DefaultWorldCatalogue()) {
				if (entry.Key == key) {
					return entry.OnByDefault;
				}
			}
			return false;
		}

		return std::find(Prefs.DefaultWorlds.begin(), Prefs.DefaultWorlds.end(), key) !=
			   Prefs.DefaultWorlds.end();
	}

	void Editor::SetDefaultWorldEnabled(std::string_view key, bool enabled) {
		// **The first tick writes the whole current set, not just the one row.**
		// Until somebody touches this page the answer comes from the catalogue,
		// so recording one change alone would drop every default that was on -
		// unticking `Rings` would silently untick `MeshGrid` and `Hallway` too.
		if (!Prefs.DefaultWorldsChosen) {
			Prefs.DefaultWorlds.clear();
			for (const DefaultWorldEntry &entry : DefaultWorldCatalogue()) {
				if (entry.OnByDefault) {
					Prefs.DefaultWorlds.emplace_back(entry.Key);
				}
			}
			Prefs.DefaultWorldsChosen = true;
		}

		const auto found = std::find(Prefs.DefaultWorlds.begin(), Prefs.DefaultWorlds.end(), key);
		if (enabled && found == Prefs.DefaultWorlds.end()) {
			Prefs.DefaultWorlds.emplace_back(key);
		} else if (!enabled && found != Prefs.DefaultWorlds.end()) {
			Prefs.DefaultWorlds.erase(found);
		}
	}

	// A game read from its file and not yet open.
	struct StagedGame {
		engine::world::Universe Worlds;
		engine::game::GameInfo Info;
		// Where its cells come from: what travels with the file before this
		// machine's own sources, as its other content does.
		ContentSources Content;
		std::filesystem::path Path;

		StagedGame(const engine::world::UniverseSettings &settings, ContentSources content)
			: Worlds(settings), Content(std::move(content)) {}
	};

	std::unique_ptr<StagedGame>
	Editor::StageGame(const std::filesystem::path &path, std::span<const engine::delivery::Source> remote) {
		if (WorldLifecycleBlocked()) {
			Say("cannot open a game during an editor callback", LogLevel::Warning);
			return nullptr;
		}
		auto game = std::make_unique<StagedGame>(Universe->Settings(), Content);
		game->Path = path;
		std::string error;
		if (!game->Worlds.ConfigurePresentation(1)) {
			Say("open failed: could not configure portal image transport", LogLevel::Error);
			return nullptr;
		}
		const engine::game::GameInfo &info = game->Info;
		if (!engine::game::LoadGame(game->Worlds, path, game->Info, error)) {
			Say("open failed: " + error, LogLevel::Error);
			return nullptr;
		}
		game->Content.SetUniverseContent(
			info.Assets,
			{remote.begin(), remote.end()},
			info.Assets.empty() && remote.empty() ? std::string{} : info.PublisherKey
		);
		return game;
	}

	bool
	Editor::OpenGame(const std::filesystem::path &path, std::span<const engine::delivery::Source> remote) {
		const std::unique_ptr<StagedGame> game = StageGame(path, remote);
		return game != nullptr && InstallGame(*game);
	}

	void Editor::BeginOpenGame(
		const std::filesystem::path &path,
		std::vector<engine::delivery::Source> remote,
		std::function<void()> opened
	) {
		// Shared because a task's continuation is copied.
		const std::shared_ptr<StagedGame> game = StageGame(path, remote);
		if (game == nullptr) return;
		const auto install = [this, game, opened = std::move(opened)](FetchedCells *cells) {
			if (InstallGame(*game, cells) && opened) opened();
		};
		std::vector<std::string> bundles = MissingCellBundles(game->Worlds, game->Worlds.Worlds());
		if (bundles.empty()) {
			install(nullptr);
			return;
		}
		BeginCellWait("Open Game", std::move(bundles), game->Content, [install](FetchedCells &cells) {
			install(&cells);
		});
	}

	void Editor::BeginCellWait(
		const char *title,
		std::vector<std::string> bundles,
		ContentSources content,
		std::function<void(FetchedCells &)> then
	) {
		if (State->CellWait) {
			Say("another game is still loading its cells", LogLevel::Warning);
			return;
		}
		State->CellWait = std::make_unique<EditorState::CellWaitTask>();
		EditorState::CellWaitTask &wait = *State->CellWait;
		wait.Title = title;
		wait.Then = std::move(then);
		wait.Fetched = wait.Work.Start(
			"studio.cell-bundles", [&wait, bundles = std::move(bundles), content = std::move(content)] {
				return FetchCellBundles(
					bundles,
					content,
					[&wait](float fraction) {
						wait.Fraction.store(fraction, std::memory_order_relaxed);
						return !wait.Cancelled.load(std::memory_order_relaxed);
					},
					wait.Cells
				);
			}
		);
	}

	void Editor::PumpCellWait() {
		if (!State->CellWait) return;
		State->CellWait->Work.Poll();
		if (!State->CellWait->Fetched.Ready() || WorldLifecycleBlocked()) return;
		// Taken first, so that what it opens may wait for cells again.
		const std::unique_ptr<EditorState::CellWaitTask> wait = std::move(State->CellWait);
		bool fetched = false;
		try {
			fetched = wait->Fetched.Value();
		} catch (const std::exception &failure) {
			Say(std::string("loading cells failed: ") + failure.what(), LogLevel::Error);
			return;
		}
		if (fetched)
			wait->Then(wait->Cells);
		else
			Say("cancelled, nothing was loaded", LogLevel::Warning);
	}

	bool Editor::InstallGame(StagedGame &game, FetchedCells *cells) {
		engine::world::Universe &candidate = game.Worlds;
		engine::game::GameInfo &info = game.Info;
		const std::filesystem::path &path = game.Path;
		std::string error;
		if (!RestoreStreamedWorlds(candidate, candidate.Worlds(), game.Content, error, cells)) {
			Say("open failed: " + error, LogLevel::Error);
			return false;
		}
		RetireAllGuiInput();
		ResetWorldReferences();

		ReleaseProceduralPreview();
		ReleaseImageComposerPreview();
		EndAllRuns();
		StopAllPlaytestPlugins();

		// `LoadGame` replaces worlds. A plugin VM retains a Store reference, so
		// keeping it alive across this call would leave it pointing into freed
		// storage even when the replacement succeeds.
		StudioPluginBindings.OnChanged({});
		Plugins.clear();
		UnloadPlugins(ScriptPlugins);
		StopCppPlugins(CppPlugins);

		if (PortalImages) {
			PortalImages->Clear();
		}
		for (const WorldId world : Universe->Worlds()) {
			ReleaseWorldResidency(world);
		}

		ClearScriptTabs();
		ClearSelection();
		Trees.clear();
		if (Commands != nullptr) Commands->Clear();
		State->Planets.Forget({});
		Universe->ReplaceWith(candidate);

		GameName = info.Name;
		UniverseFileSettings.HttpEnabled = info.HttpEnabled;
		UniverseFileSettings.RecursiveWorldDiscovery = info.RecursiveWorldDiscovery;
		UniverseFileSettings.PublisherKey = info.PublisherKey;
		UniverseFileSettings.Cdns = info.Cdns;
		UniverseFileSettings.DataStore = info.DataStore;
		if (info.DataStore.Enabled) {
			Prefs.DataStoreEnabled = true;
			if (const auto backend = engine::datastore::BackendOf(info.DataStore.Backend)) {
				Prefs.DataStoreBackend = *backend;
			}
		}
		(void)ConfigureDataStore();
		RenderingProfiles = std::move(info.RenderingProfiles);
		Content.SetUniverseAssets(info.Assets);
		RebuildContentClients();
		if (RenderingProfiles.Count() == 0) {
			RenderingProfiles.Set(
				engine::world::FrameName(engine::world::RenderingProfile::DefaultPBR),
				engine::graph::DefaultPbrDocument()
			);
		}
		PipelineSelected.clear();
		UniverseNameDraft = std::string(GameName.Text());
		GamePath = path;
		DiffLoaded = false;
		SavedChangesFor.clear();
		Modified = false;
		InstanceCounts.clear();

		// The client's half, on every world the file brought. A world with no
		// draw list renders as an empty frame, which reads as a broken renderer
		// rather than as a missing system.
		for (const WorldId id : Universe->Worlds()) {
			PrepareWorldIn(id);
		}

		Active = Universe->Worlds().empty() ? WorldId{} : Universe->Worlds().front();
		SelectionWorld = Active;
		// An open game returns to authoring, where its scenes are. A closed Worlds
		// panel stays closed: see `OpenPanels`.
		FocusWorlds = 4;

		// **Remembered on a successful open rather than on the attempt.** A path
		// that failed to load is not one to offer again from a menu - the list
		// exists to get somebody back to work, and a row that reproduces an
		// error is the opposite of that.
		Recent.Remember(path);

		// **Restarted against the world that just replaced theirs.** Every
		// plugin holds a `Store &` from the universe this call has just torn
		// down, so carrying them across would be a reference into storage that
		// is gone - which is a crash rather than a stale reading.
		if (Running) {
			LoadPlugins();
		}

		Say("opened " + path.string() + " - " + std::to_string(info.Worlds.size()) + " world(s)");
		return true;
	}

	bool Editor::PrepareUniverseOpen(const std::filesystem::path &path) {
		engine::world::Universe staged;
		engine::game::GameInfo info;
		std::string error;
		if (!engine::game::LoadUniverse(staged, path, info, error)) {
			Say("open failed: " + error, LogLevel::Error);
			return false;
		}

		PendingUniverseOpenPath = path;
		PendingUniverseOpenInfo = std::move(info);
		AllowUniverseHttp = false;
		UniverseLoadScope = 0;
		AskingUniverseLoadPermissions = true;
		return true;
	}

	void Editor::AcceptUniverseOpen() {
		const std::filesystem::path path = PendingUniverseOpenPath;
		const std::filesystem::path assets = PendingUniverseOpenInfo.Assets;
		const std::string publisherKey = PendingUniverseOpenInfo.PublisherKey;
		const std::vector<engine::game::UniverseCdn> cdns = PendingUniverseOpenInfo.Cdns;
		const bool allowHttp = AllowUniverseHttp && PendingUniverseOpenInfo.HttpEnabled;
		// Zero is every world; otherwise the 1-based row of the one to keep.
		const Name scope =
			UniverseLoadScope != 0 && UniverseLoadScope <= PendingUniverseOpenInfo.Worlds.size()
				? PendingUniverseOpenInfo.Worlds[UniverseLoadScope - 1]
				: Name{};
		AskingUniverseLoadPermissions = false;
		PendingUniverseOpenPath.clear();

		std::vector<engine::delivery::Source> sources;
		if (allowHttp) {
			for (const engine::game::UniverseCdn &cdn : cdns) {
				sources.push_back(
					engine::delivery::Source{
						.Name = cdn.Name,
						.Kind = engine::delivery::SourceKind::Http,
						.Location = cdn.Location,
						.Enabled = true,
						.Role = engine::delivery::SourceRole::Read,
					}
				);
			}
		}
		const auto opened = [this, scope, assets, sources, allowHttp, publisherKey] {
			// **One world, with the universe's assets and CDNs around it.** The
			// others are removed after the whole file loaded, so the kept world
			// resolves its content exactly as it would beside them. The path is
			// dropped so Save asks for a new file instead of writing one world
			// over the universe it came from.
			if (scope.IsValid()) {
				std::vector<WorldId> others;
				WorldId kept;
				for (const WorldId id : Universe->Worlds()) {
					if (Universe->NameOf(id) == scope && !kept.IsValid()) {
						kept = id;
					} else {
						others.push_back(id);
					}
				}
				if (kept.IsValid()) {
					for (const WorldId id : others) {
						RemoveWorld(id);
					}
					Active = kept;
					SelectionWorld = kept;
					ClearSelection();
					if (Commands != nullptr) Commands->Clear();
					State->Planets.Forget({});
					GamePath.clear();
					Modified = false;
					Say("opened '" + std::string(Label(scope)) + "' alone; Save As writes it to a new file");
				} else {
					Say("the universe has no world named '" + std::string(Label(scope)) +
							"', so every world was opened",
						LogLevel::Warning);
				}
			}

			Content.SetUniverseContent(
				assets, sources, (allowHttp || !assets.empty()) ? publisherKey : std::string{}
			);
			RebuildContentClients();
		};
		BeginOpenGame(path, sources, opened);
	}

	void Editor::SyncRojo(const std::filesystem::path &project) {
		if (Universe == nullptr || !Active.IsValid()) {
			Say("no scene to sync into", engine::core::LogLevel::Warning);
			return;
		}

		std::ifstream in(project, std::ios::binary);
		if (!in) {
			Say("could not read " + project.string(), engine::core::LogLevel::Error);
			return;
		}

		std::ostringstream buffer;
		buffer << in.rdbuf();

		RojoProject parsed;
		std::string error;
		if (!ParseRojoProject(buffer.str(), parsed, error)) {
			Say("not a Rojo project: " + error, engine::core::LogLevel::Error);
			return;
		}

		// **Relative to the project file, not to the working directory.** A
		// launcher's cwd must not decide which tree gets read - the same rule
		// `Keybinds::Load` gives for the configuration beside the binary.
		const std::filesystem::path root = project.parent_path();

		RojoSyncReport report;
		bool built = false;
		Universe->Enter(Active, [&](Store &store) {
			built = SyncRojoProject(parsed, root, store, report, error);
		});

		if (!built) {
			Say("sync failed: " + error, engine::core::LogLevel::Error);
			return;
		}

		Say("synced " + std::to_string(report.Instances) + " instances, " + std::to_string(report.Scripts) +
			" scripts from " + parsed.Name);

		for (const std::string &missing : report.Missing) {
			Say("  no such path: " + missing, engine::core::LogLevel::Warning);
		}

		// **Capped, because a project with a thousand unrecognised files would
		// otherwise be a thousand log lines nobody reads.** The count is still
		// reported, so the information is there without the flood.
		size_t shown = 0;
		for (const std::string &note : report.Notes) {
			if (shown++ >= 8) {
				Say("  ... and " + std::to_string(report.Notes.size() - 8) + " more notes");
				break;
			}
			Say("  " + note);
		}

		Modified = true;
		Touch(Active);
	}

	void Editor::SyncRojoThroughRoblox(const std::filesystem::path &project) {
		if (Universe == nullptr || !Active.IsValid()) {
			Say("no scene to sync into", engine::core::LogLevel::Warning);
			return;
		}
		RobloxImportOptions options;
		options.DisableScripts = RobloxImportDisableScripts;
		options.BasePlace = std::filesystem::path(RojoBasePlace);
		RobloxWorldPortResult result;
		std::string error;
		bool built = false;
		const engine::world::WorldStatus status = Universe->Enter(Active, [&](Store &store) {
			built = ImportRobloxRojoProject(store, project, options, result, error);
		});
		if (status != engine::world::WorldStatus::Ok) {
			Say("Roblox sync failed: the scene is not available", engine::core::LogLevel::Error);
			return;
		}
		if (!built) {
			// The base place may already be in the world when the project
			// half fails, so the world is marked changed either way.
			Modified = true;
			Touch(Active);
			Say("Roblox sync failed: " + error, engine::core::LogLevel::Error);
			return;
		}
		Say("synced " + std::to_string(result.Import.Instances) + " instances, " +
			std::to_string(result.Import.Scripts) + " scripts through the Roblox translator");
		for (const std::string &missing : result.MissingPaths) {
			Say("  no such path: " + missing, engine::core::LogLevel::Warning);
		}
		// Lint findings and notes, capped like `SyncRojo`'s.
		size_t shown = 0;
		for (const RobloxScriptFinding &finding : result.Analysis.ScriptFindings) {
			if (shown++ >= 12) {
				Say("  ... and " + std::to_string(result.Analysis.ScriptFindings.size() - 12) +
						" more script findings",
					engine::core::LogLevel::Warning);
				break;
			}
			Say("  " + finding.InstancePath + ":" + std::to_string(finding.Line) + " " + finding.Name + ": " +
					finding.Message,
				engine::core::LogLevel::Warning);
		}
		shown = 0;
		for (const std::string &note : result.Import.Notes) {
			if (shown++ >= 8) {
				Say("  ... and " + std::to_string(result.Import.Notes.size() - 8) + " more notes");
				break;
			}
			Say("  " + note);
		}
		Modified = true;
		Touch(Active);
	}

	void Editor::SyncRojoWorlds(const std::filesystem::path &universe) {
		if (Universe == nullptr) {
			Say("no universe to sync into", engine::core::LogLevel::Warning);
			return;
		}

		std::ifstream in(universe, std::ios::binary);
		if (!in) {
			Say("could not read " + universe.string(), engine::core::LogLevel::Error);
			return;
		}

		std::ostringstream buffer;
		buffer << in.rdbuf();

		RojoUniverse parsed;
		std::string error;
		if (!ParseRojoUniverse(buffer.str(), parsed, error)) {
			Say("not a Rojo universe: " + error, engine::core::LogLevel::Error);
			return;
		}

		// Relative to the universe file, for the reason a project's `$path` is
		// relative to its own: a launcher's cwd must not decide which tree gets
		// read.
		const std::filesystem::path root = universe.parent_path();

		RojoUniverseReport report;
		const bool built = SyncRojoUniverse(parsed, root, *Universe, report, error);

		// **Every world is reported, including the ones that worked, and the
		// failures are not fatal to the run.** That is the whole reason the
		// worlds sync separately - an author with five folders and one typo has
		// to be told which folder, and a single "sync failed" would tell them
		// nothing they could act on.
		for (const RojoWorldSync &world : report.Worlds) {
			if (!world.Synced) {
				Say("  " + world.World + ": " + world.Error, engine::core::LogLevel::Error);
				continue;
			}

			Say("  " + world.World + ": " + std::to_string(world.Report.Instances) + " instances, " +
				std::to_string(world.Report.Scripts) + " scripts");

			for (const std::string &missing : world.Report.Missing) {
				Say("    no such path: " + missing, engine::core::LogLevel::Warning);
			}

			// Capped per world for the reason the project sync caps its own: a
			// project with a thousand unrecognised files is a thousand lines
			// nobody reads, and the count still says how many there were.
			size_t shown = 0;
			for (const std::string &note : world.Report.Notes) {
				if (shown++ >= 4) {
					Say("    ... and " + std::to_string(world.Report.Notes.size() - 4) + " more notes");
					break;
				}
				Say("    " + note);
			}
		}

		if (!built) {
			Say("sync failed: " + error, engine::core::LogLevel::Error);
			return;
		}

		Say("synced " + std::to_string(report.Synced()) + " of " + std::to_string(report.Worlds.size()) +
			" world(s) from " + universe.filename().string());

		// The active world may have been the only one, or there may not have
		// been one at all before this ran.
		if (!Active.IsValid() && !Universe->Worlds().empty()) {
			Active = Universe->Worlds().front();
			SelectionWorld = Active;
		}

		Modified = true;
		for (const WorldId id : Universe->Worlds()) {
			Touch(id);
		}
	}

	void Editor::BeginSaveAs() {
		AskingSaveAs = true;
		PathBuffer = GamePath.empty() ? std::string(Label(GameName, "Untitled")) +
											std::string(engine::game::GAME_EXTENSION)
									  : GamePath.string();
	}

	bool Editor::WriteGameFile(const std::filesystem::path &path, std::string &error) const {
		if (path.extension() == engine::game::UNIVERSE_EXTENSION)
			return engine::game::SaveUniverse(
				*Universe, GameName, RenderingProfiles, path, UniverseOptions(true), error
			);
		return engine::game::SaveGame(*Universe, GameName, RenderingProfiles, path, error);
	}

	bool Editor::SaveGame(const std::filesystem::path &path) {
		// **Not while a scene runs.** Play runs on the authored world, so the
		// file would get the play state, and Stop would then restore an
		// authored scene the file no longer matches.
		if (AnyRunning()) {
			Say("stop the running scenes before saving", engine::core::LogLevel::Warning);
			return false;
		}

		// **Unsaved script buffers are flushed into their worlds first.**
		// Otherwise the file on disk is the game minus whatever is currently
		// being typed, which is the version of "saved" nobody means.
		if (!FlushExportBuffers()) return false;

		// Capture the exact old bytes before the writer replaces them. A first
		// save has no previous document and therefore no synthetic history row.
		std::string previousDocument;
		bool hadPreviousDocument = false;
		{
			std::ifstream previous(path, std::ios::binary);
			if (previous) {
				std::ostringstream buffer;
				buffer << previous.rdbuf();
				if (previous.eof() || !previous.fail()) {
					previousDocument = buffer.str();
					hadPreviousDocument = true;
				}
			}
		}

		std::string error;
		if (!WriteGameFile(path, error)) {
			Say("save failed: " + error, LogLevel::Error);
			return false;
		}

		GamePath = path;
		Modified = false;
		DiffLoaded = false;

		if (hadPreviousDocument) {
			std::ifstream saved(path, std::ios::binary);
			std::ostringstream buffer;
			buffer << saved.rdbuf();
			if (!saved || (saved.fail() && !saved.eof())) {
				Say("saved, but could not read the new file for Changes history", LogLevel::Warning);
			} else {
				std::string historyError;
				if (!RecordSavedChange(path, previousDocument, buffer.str(), historyError)) {
					Say("saved, but Changes history failed: " + historyError, LogLevel::Warning);
				}
			}
		}

		// A Save As is how a game gets its real name, so the list has to follow
		// it - otherwise the menu would go on offering the scratch file it was
		// saved from.
		Recent.Remember(path);

		Say("saved " + path.string());
		return true;
	}

	engine::game::UniverseFileOptions Editor::UniverseOptions(bool includePublicCdns) const {
		engine::game::UniverseFileOptions options = UniverseFileSettings;
		options.Cdns.clear();
		const std::string &publisher =
			Content.UniversePublisherKey.empty() ? Content.PublisherKey : Content.UniversePublisherKey;
		if (!publisher.empty()) {
			options.PublisherKey = publisher;
		}
		if (includePublicCdns) {
			for (const engine::delivery::Source &source : Content.ToSettings().Sources) {
				if (source.Enabled && source.Readable() &&
					source.Kind == engine::delivery::SourceKind::Http) {
					options.Cdns.push_back({source.Name, source.Location});
				}
			}
			if (options.Cdns.empty()) {
				options.Cdns = UniverseFileSettings.Cdns;
			}
		}
		options.HttpEnabled = includePublicCdns && !options.Cdns.empty();
		options.DataStore.Enabled = Prefs.DataStoreEnabled;
		options.DataStore.Backend = engine::datastore::Describe(Prefs.DataStoreBackend);
		options.DataStore.Root = "stores";
		return options;
	}

	bool Editor::FlushExportBuffers() {
		for (OpenScript &tab : Scripts) {
			if (!RefreshExternalScript(tab, true) || tab.External.Conflict) {
				Say("resolve the external editor conflict before saving", LogLevel::Warning);
				return false;
			}
		}
		for (OpenScript &tab : Scripts) {
			if (tab.Modified && !SaveScriptTab(tab)) return false;
		}
		return true;
	}

	bool Editor::ExportInProgress() const {
		return ActiveExportRequest.has_value();
	}

	ExportPhase Editor::CurrentExportPhase() const {
		return ActiveExportPhase;
	}

	bool Editor::BeginExport(const ExportRequest &request) {
		if (ExportInProgress()) {
			Say("another export is already running", LogLevel::Warning);
			return false;
		}
		if (Universe == nullptr ||
			(request.Product == engine::game::ExportProduct::WorldFile && !Active.IsValid())) {
			Say("no world to export", LogLevel::Warning);
			return false;
		}
		const ExportPreflight preflight =
			PreflightExport(request, *Universe, Content, SourcedContentClient(), Active);
		if (!preflight.Validation.Passed()) {
			Say("export preflight has blocking findings", LogLevel::Error);
			return false;
		}

		if (!FlushExportBuffers()) return false;
		ExportStagingRoot = CreateExportStaging(request.Destination);
		if (ExportStagingRoot.empty()) {
			Say("export failed: could not create staging directory", LogLevel::Error);
			return false;
		}
		ActiveExportRequest = request;
		ActiveExportPhase = ExportPhase::SerializeWorlds;

		std::string error;
		std::filesystem::path stagedDocument;
		bool serialized = false;
		if (request.Product == engine::game::ExportProduct::WorldFile) {
			stagedDocument = ExportStagingRoot / request.Destination.filename();
			serialized = engine::game::ExportWorld(*Universe, Active, stagedDocument, error);
		} else if (request.Product == engine::game::ExportProduct::UniverseFolder) {
			stagedDocument = ExportStagingRoot / request.Destination.filename();
			serialized = engine::game::SaveUniverse(
				*Universe,
				GameName,
				RenderingProfiles,
				stagedDocument,
				UniverseOptions(request.IncludePublicCdns),
				error
			);
		} else {
			stagedDocument = ExportStagingRoot / "game.auniverse";
			serialized = engine::game::SaveUniverse(
				*Universe,
				GameName,
				RenderingProfiles,
				stagedDocument,
				UniverseOptions(request.IncludePublicCdns),
				error
			);
		}
		if (!serialized) {
			Say("export failed: " + error, LogLevel::Error);
			CancelExport();
			ActiveExportPhase = ExportPhase::Failed;
			return false;
		}

		if (!request.IncludeProcessedAssets && !request.IncludeRawAuthoring) {
			engine::game::ProjectValidationReport report;
			ActiveExportPhase = ExportPhase::PublishResult;
			const bool published = PublishExportTree(request, ExportStagingRoot, report);
			std::error_code ignored;
			std::filesystem::remove_all(ExportStagingRoot, ignored);
			ActiveExportRequest.reset();
			ExportStagingRoot.clear();
			ActiveExportPhase = published ? ExportPhase::Complete : ExportPhase::Failed;
			Say(published ? "exported to " + request.Destination.string() : "export publication failed",
				published ? LogLevel::Info : LogLevel::Error);
			return published;
		}

		const std::span<const std::filesystem::path> rawSources =
			request.IncludeRawAuthoring ? std::span<const std::filesystem::path>(Content.RawFolders)
										: std::span<const std::filesystem::path>{};
		const std::filesystem::path rawDestination =
			request.Product == engine::game::ExportProduct::ProjectZip && request.IncludeRawAuthoring
				? ExportStagingRoot / "authoring"
				: std::filesystem::path{};
		if (!BeginAssetGrounding(
				ExportAssetGrounding,
				ExportStagingRoot / "assets",
				rawSources,
				rawDestination,
				request.IncludeProcessedAssets
			)) {
			Say("export failed: could not start asset staging", LogLevel::Error);
			CancelExport();
			ActiveExportPhase = ExportPhase::Failed;
			return false;
		}
		ActiveExportPhase =
			request.IncludeProcessedAssets ? ExportPhase::ValidateCatalogue : ExportPhase::CopyRawFiles;
		Say("export started: " + request.Destination.string());
		return true;
	}

	void Editor::CancelExport() {
		CancelAssetGrounding(ExportAssetGrounding, ContentClient.get());
		std::error_code ignored;
		if (!ExportStagingRoot.empty()) {
			std::filesystem::remove_all(ExportStagingRoot, ignored);
		}
		ActiveExportRequest.reset();
		ExportStagingRoot.clear();
		ActiveExportPhase = ExportPhase::Cancelled;
	}

	void Editor::FinishAssetExport() {
		if (!ActiveExportRequest) {
			return;
		}
		const ExportRequest request = *ActiveExportRequest;
		engine::game::ProjectValidationReport report;
		bool published = false;
		if (request.Product == engine::game::ExportProduct::ProjectZip) {
			ActiveExportPhase = ExportPhase::BuildArchive;
			const engine::game::UniverseFileOptions universeOptions =
				UniverseOptions(request.IncludePublicCdns);
			engine::game::ProjectPackageOptions packageOptions;
			packageOptions.PublisherKey = universeOptions.PublisherKey;
			packageOptions.Delivery = request.Delivery;
			packageOptions.Cdns = universeOptions.Cdns;
			packageOptions.CreationProfile = "studio";
			packageOptions.ReplaceExisting = request.ReplaceExisting;
			engine::game::ProjectPackageInfo written;
			published = engine::game::WriteProjectPackage(
				ExportStagingRoot, request.Destination, packageOptions, written, report
			);
			if (published) {
				ActiveExportPhase = ExportPhase::VerifyArchive;
			}
		} else {
			ActiveExportPhase = ExportPhase::PublishResult;
			published = PublishExportTree(request, ExportStagingRoot, report);
		}

		std::error_code ignored;
		std::filesystem::remove_all(ExportStagingRoot, ignored);
		ActiveExportRequest.reset();
		ExportStagingRoot.clear();
		ExportAssetGrounding = {};
		ActiveExportPhase = published ? ExportPhase::Complete : ExportPhase::Failed;
		if (published) {
			Say("exported to " + request.Destination.string());
			return;
		}
		if (report.Findings.empty()) {
			Say("export failed", LogLevel::Error);
		} else {
			Say("export failed: " + report.Findings.front().Explanation, LogLevel::Error);
		}
	}

	bool Editor::ImportWorldFile(const std::filesystem::path &path) {
		if (WorldImportActive) {
			Say("another world import is already running", LogLevel::Warning);
			return false;
		}
		engine::game::RegisterGameClasses();
		PreparedWorld = {};
		WorldImportError.clear();
		WorldImportCommitPending = false;
		WorldImportDestination = {};
		WorldImportFraction.store(0.0f, std::memory_order_relaxed);
		ActiveWorldImportPhase.store(engine::game::WorldImportPhase::Read, std::memory_order_relaxed);
		WorldImportActive = true;
		State->WorldImport = std::make_unique<EditorState::WorldImportTask>();
		const std::atomic<bool> &cancelled = State->WorldImport->Cancelled;
		const auto cells = [content = Content, &cancelled](
							   engine::ecs::Store &store,
							   std::string_view place,
							   const std::function<void(float)> &progress,
							   std::string &error
						   ) {
			return FillStreamedWorld(
				store,
				place,
				content,
				[&](float fraction) {
					progress(fraction);
					return !cancelled.load(std::memory_order_relaxed);
				},
				error
			);
		};
		State->WorldImport->Prepared =
			State->WorldImport->Work.Start("studio.world-import", [this, path, cells] {
				return engine::game::PrepareWorldImport(
					path,
					PreparedWorld,
					WorldImportError,
					[this](engine::game::WorldImportPhase phase, float fraction) {
						ActiveWorldImportPhase.store(phase, std::memory_order_relaxed);
						float overall = 0.0f;
						switch (phase) {
						case engine::game::WorldImportPhase::Read:
							overall = 0.25f * fraction;
							break;
						case engine::game::WorldImportPhase::Decode:
							overall = 0.25f;
							break;
						case engine::game::WorldImportPhase::Build:
							overall = 0.50f;
							break;
						case engine::game::WorldImportPhase::Cells:
							overall = 0.55f + 0.25f * fraction;
							break;
						case engine::game::WorldImportPhase::Encode:
							overall = 0.80f + 0.15f * fraction;
							break;
						case engine::game::WorldImportPhase::Commit:
							overall = 0.95f;
							break;
						}
						WorldImportFraction.store(overall, std::memory_order_relaxed);
					},
					cells
				);
			});
		Say("import started: " + path.string());
		return true;
	}

	bool Editor::WorldImportInProgress() const {
		return WorldImportActive;
	}

	void Editor::PumpWorldImport() {
		if (!WorldImportActive) {
			return;
		}
		State->WorldImport->Work.Poll();
		if (!State->WorldImport->Prepared.Ready()) {
			return;
		}
		if (!WorldImportCommitPending) {
			bool prepared = false;
			try {
				prepared = State->WorldImport->Prepared.Value();
			} catch (const std::exception &failure) {
				WorldImportError = failure.what();
			}
			if (!prepared) {
				WorldImportActive = false;
				DemoRunMode = RunMode::Edit;
				Say("import failed: " + WorldImportError, LogLevel::Error);
				return;
			}

			WorldImportDestination = PreparedWorld.Settings.Name;
			if (Universe->Find(WorldImportDestination).IsValid()) {
				const std::string base(WorldImportDestination.Text());
				WorldImportDestination = {};
				for (uint32_t suffix = 2; suffix < 1000; suffix++) {
					const Name candidate(base + " " + std::to_string(suffix));
					if (!Universe->Find(candidate).IsValid()) {
						WorldImportDestination = candidate;
						break;
					}
				}
			}
			if (!WorldImportDestination.IsValid()) {
				WorldImportActive = false;
				DemoRunMode = RunMode::Edit;
				Say("import failed: could not find a free world name", LogLevel::Error);
				return;
			}
			WorldImportCommitPending = true;
			ActiveWorldImportPhase.store(engine::game::WorldImportPhase::Commit, std::memory_order_relaxed);
			WorldImportFraction.store(0.95f, std::memory_order_relaxed);
			return;
		}

		const WorldId imported = engine::game::CommitWorldImport(
			*Universe, PreparedWorld, WorldImportDestination, WorldImportError
		);
		WorldImportActive = false;
		WorldImportCommitPending = false;
		const RunMode start = std::exchange(DemoRunMode, RunMode::Edit);
		if (!imported.IsValid()) {
			Say("import failed: " + WorldImportError, LogLevel::Error);
			return;
		}

		PrepareWorldIn(imported);

		// The startup demo opens at the `--camera` pose rather than the default one.
		if (DemoCameraPose) {
			CameraFrame = DemoCameraPose->Frame;
			CameraYaw = DemoCameraPose->Yaw;
			CameraPitch = DemoCameraPose->Pitch;
			CameraMemory.Place(imported, *DemoCameraPose);
			DemoCameraPose.reset();
		}

		Active = imported;
		SelectionWorld = imported;
		ClearSelection();
		MarkModified();
		if (start != RunMode::Edit) QueueRunOnce(imported, start);

		Say("imported '" + std::string(Label(Universe->NameOf(imported))) + "'");
	}

	void Editor::BeginImportUniverse(const std::filesystem::path &path) {
		engine::world::Universe staged;
		engine::game::GameInfo info;
		std::string error;
		// A file that cannot be read is reported by the import itself.
		const bool read = engine::game::LoadGame(staged, path, info, error);
		std::vector<std::string> bundles;
		if (read) bundles = MissingCellBundles(staged, staged.Worlds());
		if (bundles.empty()) {
			(void)ImportUniverseFile(path);
			return;
		}
		ContentSources packaged = Content;
		packaged.SetUniverseContent(info.Assets, {}, info.Assets.empty() ? std::string{} : info.PublisherKey);
		BeginCellWait(
			"Import Universe", std::move(bundles), std::move(packaged), [this, path](FetchedCells &cells) {
				(void)ImportUniverseFile(path, &cells);
			}
		);
	}

	bool Editor::ImportUniverseFile(const std::filesystem::path &path, FetchedCells *fetched) {
		engine::game::GameInfo info;
		std::string error;

		size_t imported = engine::game::ImportUniverse(*Universe, path, info, error);
		// A world whose cells cannot be read is left out, and the rest stay.
		ContentSources packaged = Content;
		packaged.SetUniverseContent(info.Assets, {}, info.Assets.empty() ? std::string{} : info.PublisherKey);
		std::erase_if(info.Worlds, [&](Name name) {
			const WorldId world = Universe->Find(name);
			std::string refused;
			if (!world.IsValid() || RestoreStreamedWorlds(*Universe, {&world, 1}, packaged, refused, fetched))
				return false;
			Universe->Destroy(world);
			imported--;
			error = refused;
			return true;
		});

		if (imported == 0) {
			Say("import failed: " + error, LogLevel::Error);
			return false;
		}

		// Rendering profiles belong to the imported universe, not to any one
		// world. Merge them once and redirect only the imported worlds when a
		// same-named profile already means something different here.
		const std::unordered_map<uint32_t, Name> importedProfileNames =
			engine::graph::MergePipelines(RenderingProfiles, info.RenderingProfiles, info.Name.Text());

		for (const Name worldName : info.Worlds) {
			const WorldId importedWorld = Universe->Find(worldName);
			if (!importedWorld.IsValid()) {
				continue;
			}
			const Name sourceProfile = Universe->SettingsOf(importedWorld).RenderingProfile;
			const auto renamed = importedProfileNames.find(sourceProfile.Id());
			if (renamed != importedProfileNames.end()) {
				(void)Universe->SetRenderingProfile(importedWorld, renamed->second);
			}
		}
		PipelineSelected.clear();

		// The client's half and the fixtures, on every world that arrived -
		// the same two things `OpenGame` does, for the same reasons. A world
		// with no draw list renders as an empty frame.
		for (const WorldId id : Universe->Worlds()) {
			PrepareWorldIn(id);
		}

		InstanceCounts.clear();

		// Land on the first world that arrived, because an import somebody
		// cannot see is one they will do twice.
		if (!info.Worlds.empty()) {
			if (const WorldId first = Universe->Find(info.Worlds.front()); first.IsValid()) {
				Active = first;
				SelectionWorld = first;
			}
		}

		ClearSelection();
		MarkModified();

		// **Partial success is still success, and it says so.** `ImportUniverse`
		// keeps the worlds that read before the one that failed, so reporting
		// only the error would describe a universe that is not the one on
		// screen.
		if (!error.empty()) {
			Say("imported " + std::to_string(imported) + " world(s), then stopped: " + error,
				LogLevel::Warning);
			return true;
		}

		Say("imported " + std::to_string(imported) + " world(s) from " + path.string());
		return true;
	}

	WorldId Editor::AddWorld(Name name) {
		// This API returns a prepared world synchronously, so it cannot accept
		// Universe::Create's deferred creation during a tick.
		if (Universe->TickInFlight()) {
			Say("could not create world during a tick", LogLevel::Error);
			return {};
		}

		WorldSettings settings;
		settings.Name = name;
		settings.TickRate = Settings.TickRate;

		WorldStatus status = WorldStatus::Ok;
		const WorldId id = Universe->Create(settings, &status);
		if (status != WorldStatus::Ok || !id.IsValid()) {
			Say("could not create world '" + std::string(Label(name)) + "'", LogLevel::Error);
			return {};
		}

		PrepareWorldIn(id);

		// **`WorldId` is a reused slot**, so a cached count keyed by one can
		// outlive the world it counted and be shown for the next world to take
		// that slot. Cheaper to drop the lot on a change than to key the cache
		// on something that survives.
		InstanceCounts.clear();

		MarkModified();
		return id;
	}

	void Editor::RemoveWorld(WorldId world) {
		if (Universe == nullptr || !world.IsValid() || !Universe->NameOf(world).IsValid()) {
			return;
		}
		const auto refuse = [this](const char *reason) {
			ShowOutput = true;
			ShowWarnings = true;
			FocusOutput = 3;
			Say(reason, LogLevel::Warning);
		};
		if (WorldLifecycleBlocked()) {
			refuse("cannot remove a world during an editor callback");
			return;
		}
		bool serving = IsRunning(world) || IsReplicaWorld(world);
		for (const WorldRun &run : Runs) {
			for (const auto &link : run.Links) {
				if (link != nullptr && link->IsRunning() && link->AuthorityWorld() == world) serving = true;
			}
		}
		if (serving || Universe->IsRemote(world)) {
			refuse("cannot remove a remote or running world");
			return;
		}
		if (Commands != nullptr && Commands->IsRecordingInProgress()) {
			refuse("finish the current edit before removing a world");
			return;
		}
		for (OpenScript &tab : Scripts) {
			if (tab.World == world &&
				(!RefreshExternalScript(tab, true) || tab.Modified || tab.External.Conflict)) {
				refuse(
					"save or discard the world's unsaved script buffers before "
					"removing it"
				);
				return;
			}
		}
		RetireWorldGuiInput(world);
		if (Team != nullptr && Team->Edits() != nullptr) {
			Team->Leave(engine::core::Clock::Seconds());
			TeamStatus = "left team create";
			Say("left team create before removing a world");
		}
		const bool wasActive = Active == world;
		const bool reloadStudioPlugins = wasActive && (!ScriptPlugins.empty() || !CppPlugins.empty());
		DetachStudioPlugins(world);

		// Tabs first. A script tab holding an entity in a world that no longer
		// exists is a save that writes into freed storage.
		for (size_t index = Scripts.size(); index > 0; index--) {
			if (Scripts[index - 1].World == world) {
				CloseScriptTab(index - 1);
			}
		}

		const std::string name(Label(Universe->NameOf(world)));
		ReleaseWorldResidency(world);
		if (Commands != nullptr) Commands->Forget(world);
		State->Planets.Forget(world);
		for (ViewportState &viewport : Extras) {
			if (viewport.World == world) viewport.World = {};
		}
		const auto destroyed = Universe->Destroy(world);
		if (destroyed == engine::world::WorldStatus::Ok && !Universe->NameOf(world).IsValid())
			ForgetWorldViewportCameras(world);

		if (wasActive) {
			const auto remaining = Universe->Worlds();
			Active = remaining.empty() ? WorldId{} : remaining.front();
		}
		if (SelectionWorld == world || !SelectionWorld.IsValid()) {
			SelectionWorld = Active;
			ClearSelection();
		}
		// World actions run after removal, so a queued ID must not reach a reused
		// slot.
		if (PendingActivate == world) PendingActivate = {};
		std::erase_if(PendingRuns, [world](const PendingRunAction &action) {
			return !action.All && action.World == world;
		});
		std::erase_if(ReadyRuns, [world](const PendingRunAction &action) {
			return !action.All && action.World == world;
		});
		if (PendingDuplicateWorld == world) PendingDuplicateWorld = {};
		if (PendingTeleport == world) PendingTeleport = {};
		if (PendingWorldState == world) PendingWorldState = {};
		if (PendingRenameWorld == world) {
			PendingRenameWorld = {};
			PendingRenameTo.clear();
		}
		if (RenamingWorld == world) RenamingWorld = {};
		if (reloadStudioPlugins && Active.IsValid()) {
			// Loading Studio plugins normally stops playtest plugins too.
			auto playtestPlugins = std::move(PlaytestPluginSets);
			LoadPlugins();
			PlaytestPluginSets = std::move(playtestPlugins);
		}

		InstanceCounts.clear();
		MarkModified();
		Say("removed world '" + name + "'");
	}

	// --- instances ----------------------------------------------------------

	Entity Editor::InsertInstance(WorldId world, engine::ecs::ClassId klass, Entity parent) {
		if (!world.IsValid() || !klass.IsValid()) {
			return NULL_ENTITY;
		}

		Entity created = NULL_ENTITY;
		Entity landed = NULL_ENTITY;
		const bool authoritative = AuthorityOf(world) == EditAuthority::Authoritative;

		Universe->Enter(world, [&](Store &store) {
			const engine::ecs::ClassInfo &info = engine::ecs::Classes::Describe(klass);
			const bool local = !authoritative || engine::ecs::IsClientLocalInstance(store, parent);
			created = local ? store.CreatePredictedInstance(klass, Label(info.Name))
							: store.CreateInstance(klass, Label(info.Name));
			if (created == NULL_ENTITY) {
				return;
			}
			if (local) store.Set(created, engine::ecs::ClientLocal{});

			// **Nothing selected means `Workspace`, except a `ScreenGui` belongs in
			// `StarterGui`.** An instance with no parent is an orphan: it is not in
			// the scene, nothing draws it, and `Insert Object` with an empty
			// selection would quietly produce something invisible. A ScreenGui has a
			// second containment rule: the editor compiles its template only below
			// StarterGui, and Play copies that template into PlayerGui.
			//
			// Explicit parents remain authoritative. This only supplies the parent
			// the root Insert Object command means when there is no selection.
			const Entity defaultParent =
				store.IsA(created, engine::gui::GuiClass("ScreenGui"))
					? engine::scene::ServiceOf(
						  store, engine::ecs::Classes::Find(engine::core::Name("StarterGui"))
					  )
					: engine::scene::WorkspaceOf(store);

			landed = parent != NULL_ENTITY && store.Alive(parent) ? parent : defaultParent;

			if (landed != NULL_ENTITY) {
				store.SetParent(created, landed);
			}

			// **After the parent, not before it.** The document a redo rebuilds
			// from is taken here, and one taken before `SetParent` would rebuild
			// the instance as a root - an undo followed by a redo would quietly
			// move it out of the tree.
			if (authoritative && Commands != nullptr) {
				Commands->RecordCreate(store, world, created, "Insert " + std::string(Label(info.Name)));
			}
		});

		if (created != NULL_ENTITY) {
			Select(world, created, false);
			SelectionAnchor = created;
			OpenPathTo(world, created);
			RevealSelection = true;
			if (authoritative) {
				MarkModified();
			}

			// **Invalidated on a structural change and not on every edit.** A
			// property write is what actually *names* an asset, and invalidating
			// there would rescan every world on every frame of a dragged slider
			// - which is the shape of the bug this flag was added to fix. An
			// insert or a delete is rare and bounded; anything finer is what
			// `Rescan` is for.
			GalleryScanned = false;
		}
		return created;
	}

	void Editor::DeleteSelection() {
		DeleteInstances(SelectionWorld, Selection);
	}

	void Editor::DeleteInstances(WorldId world, const std::vector<Entity> &instances) {
		// The other structural change. See `InsertInstance` for why only these
		// two.
		GalleryScanned = false;

		if (instances.empty() || !world.IsValid()) {
			return;
		}
		struct DeleteScope {
			size_t &Depth;
			explicit DeleteScope(size_t &depth) : Depth(depth) {
				++Depth;
			}
			~DeleteScope() {
				--Depth;
			}
		} deleting(DeleteActionDepth);

		// Copied, because closing a script tab walks `Selection` too and
		// erasing from underneath the loop is the classic version of this bug.
		const std::vector<Entity> doomed = instances;
		const bool authoritative = AuthorityOf(world) == EditAuthority::Authoritative;
		std::optional<CommandLog::Batch> batch;
		if (Commands != nullptr) batch.emplace(*Commands, authoritative);

		bool deleted = false;
		std::exception_ptr deletionFailure;
		Universe->Enter(world, [&](Store &store) {
			const std::unordered_set<Entity> selected(doomed.begin(), doomed.end());
			for (const Entity instance : doomed) {
				if (!store.Alive(instance)) continue;
				bool covered = false;
				for (Entity parent = store.ParentOf(instance); parent != NULL_ENTITY;
					 parent = store.ParentOf(parent)) {
					if (selected.contains(parent) && !store.Protected(parent)) {
						covered = true;
						break;
					}
				}
				if (covered) continue;
				if (store.Protected(instance)) {
					(void)store.DestroyAuthored(instance);
					continue;
				}
				const bool nestedTarget =
					std::any_of(ActiveDeleteRoots.begin(), ActiveDeleteRoots.end(), [&](const auto &active) {
						return active.first == world && store.Alive(active.second) &&
							   (active.second == instance || store.IsDescendantOf(active.second, instance));
					});
				if (nestedTarget) {
					(void)store.DestroyAuthored(instance);
					continue;
				}
				bool externalConflict = false;
				for (OpenScript &tab : Scripts) {
					if (tab.World != world || !store.Alive(tab.Instance) ||
						(tab.Instance != instance && !store.IsDescendantOf(tab.Instance, instance)))
						continue;
					if (!RefreshExternalScript(tab, true) || tab.External.Conflict) {
						externalConflict = true;
						break;
					}
				}
				if (externalConflict) {
					Say("cannot delete a script with an unresolved external edit",
						engine::core::LogLevel::Warning);
					continue;
				}

				std::vector<size_t> affected;
				struct ScriptIdentity {
					WorldId WindowWorld;
					Entity WindowInstance;
					WorldId World;
					Entity Instance;
				};
				std::vector<ScriptIdentity> affectedScripts;
				std::vector<ScriptIdentity> rawAffectedScripts;
				CommandLog::PreparedDestroy prepared;
				std::vector<CommandLog::PreparedDestroy> rawPrepared;
				bool rawCommitted = false;
				bool nestedCommitted = false;
				// Keep a fallback for a listener that destroys the root itself. If it
				// survives, replace the fallback with its state after notifications.
				auto prepareFor = [&](Entity root) {
					affected.clear();
					affectedScripts.clear();
					externalConflict = false;
					for (size_t index = 0; index < Scripts.size(); ++index) {
						OpenScript &tab = Scripts[index];
						if (tab.World != world || !store.Alive(tab.Instance) ||
							(tab.Instance != root && !store.IsDescendantOf(tab.Instance, root)))
							continue;
						affected.push_back(index);
						if (!RefreshExternalScript(tab, true) || tab.External.Conflict) {
							externalConflict = true;
							return false;
						}
					}
					for (const size_t index : affected) {
						OpenScript &tab = Scripts[index];
						if (tab.Modified && authoritative && Commands != nullptr && Commands->Enabled())
							tab.RecoveryId = Commands->Track(world, tab.Instance);
						affectedScripts.push_back(
							{tab.WindowWorld, tab.WindowInstance, tab.World, tab.Instance}
						);
					}
					if (authoritative && Commands != nullptr) {
						prepared = Commands->PrepareDestroy(
							store, world, root, "Delete " + std::string(Label(store.InstanceNameOf(root)))
						);
					}
					return true;
				};
				auto prepare = [&] { return prepareFor(instance); };
				auto prepareNested = [&](Entity root, bool raw) {
					if (!raw) return prepareFor(root);
					rawAffectedScripts.clear();
					for (OpenScript &tab : Scripts) {
						if (tab.World != world || tab.Instance != root) continue;
						if (!RefreshExternalScript(tab, true) || tab.External.Conflict) {
							externalConflict = true;
							return false;
						}
						if (tab.Modified && authoritative && Commands != nullptr && Commands->Enabled())
							tab.RecoveryId = Commands->Track(world, tab.Instance);
						rawAffectedScripts.push_back(
							{tab.WindowWorld, tab.WindowInstance, tab.World, tab.Instance}
						);
					}
					if (!authoritative || Commands == nullptr) return true;
					std::vector<CommandLog::RawIncomingReference> incoming;
					store.Each<const engine::ecs::InstanceClass>([&](Entity owner,
																	 const engine::ecs::InstanceClass &) {
						if (owner == root) return;
						const auto klass = store.ClassOf(owner);
						if (!klass.IsValid()) return;
						for (const auto &property : engine::ecs::Classes::Describe(klass).Properties) {
							if (property.Type != engine::ecs::PropertyType::Reference ||
								property.Name == engine::core::Name("Parent"))
								continue;
							engine::game::PropertyValue value;
							if (engine::game::ReadProperty(store, owner, property, value) &&
								value.Reference == root) {
								Entity stored = NULL_ENTITY;
								if (!property.Writable || property.PrepareStoredReference == nullptr ||
									!store.GetStoredReference(owner, property.Name, stored) || stored != root)
									throw std::logic_error(
										"cannot preserve incoming reference during nested removal"
									);
								incoming.push_back({owner, property.Name});
							}
						}
					});
					rawPrepared = Commands->PrepareRawNodeDestroy(
						store,
						world,
						root,
						incoming,
						"Delete " + std::string(Label(store.InstanceNameOf(root)))
					);
					return true;
				};
				auto finishNested = [&](Entity root, bool raw, bool complete) noexcept {
					if (!complete) return;
					if (raw) {
						if (authoritative && Commands != nullptr)
							Commands->CommitRawNodeDestroy(std::move(rawPrepared));
						rawCommitted = true;
						nestedCommitted = root == instance;
					} else {
						if (authoritative && Commands != nullptr)
							Commands->CommitDestroy(std::move(prepared));
						nestedCommitted = true;
					}
				};
				struct PrepareContext {
					decltype(prepare) *Outer;
					decltype(prepareNested) *Nested;
					decltype(finishNested) *Finish;
				} context{&prepare, &prepareNested, &finishNested};
				if (!prepare()) {
					Say("cannot delete a script with an unresolved external edit",
						engine::core::LogLevel::Warning);
					continue;
				}
				auto closeRemovedScripts = [&](const std::vector<ScriptIdentity> &identities) {
					for (const auto &identity : identities) {
						if (store.Alive(identity.Instance)) continue;
						const auto found =
							std::find_if(Scripts.begin(), Scripts.end(), [&](const OpenScript &tab) {
								return tab.WindowWorld == identity.WindowWorld &&
									   tab.WindowInstance == identity.WindowInstance &&
									   tab.World == identity.World && tab.Instance == identity.Instance;
							});
						if (found != Scripts.end() && !found->Modified)
							CloseScriptTab(static_cast<size_t>(found - Scripts.begin()));
					}
				};
				bool removed = false;
				struct ActiveRootScope {
					std::vector<std::pair<WorldId, Entity>> &Roots;
					ActiveRootScope(
						std::vector<std::pair<WorldId, Entity>> &roots, WorldId world, Entity root
					)
						: Roots(roots) {
						Roots.emplace_back(world, root);
					}
					~ActiveRootScope() {
						Roots.pop_back();
					}
				} activeRoot{ActiveDeleteRoots, world, instance};
				try {
					removed = store.DestroyAuthoredPrepared(
						instance,
						[](void *data) { return (*static_cast<PrepareContext *>(data)->Outer)(); },
						&context,
						true,
						[](void *data, Entity root, bool raw) {
							return (*static_cast<PrepareContext *>(data)->Nested)(root, raw);
						},
						[](void *data, Entity root, bool raw, bool complete) noexcept {
							(*static_cast<PrepareContext *>(data)->Finish)(root, raw, complete);
						}
					);
				} catch (...) {
					if (store.Alive(instance) && !rawCommitted) throw;
					deletionFailure = std::current_exception();
				}
				if (!removed && store.Alive(instance)) {
					if (rawCommitted) {
						deleted = true;
						if (authoritative) MarkModified();
						closeRemovedScripts(rawAffectedScripts);
					}
					if (deletionFailure) break;
					if (externalConflict)
						Say("cannot delete a script with an unresolved external edit",
							engine::core::LogLevel::Warning);
					continue;
				}
				if (!nestedCommitted && authoritative && Commands != nullptr)
					Commands->CommitDestroy(std::move(prepared));
				deleted = true;
				if (authoritative) MarkModified();
				closeRemovedScripts(affectedScripts);
				closeRemovedScripts(rawAffectedScripts);
				if (!removed && !nestedCommitted && authoritative && Commands != nullptr &&
					Commands->Enabled()) {
					try {
						Say("a removal listener deleted the instance; undo may omit its "
							"later edits",
							engine::core::LogLevel::Warning);
					} catch (...) {
						// A failed diagnostic must not invalidate the committed delete.
					}
				}
				if (deletionFailure) break;
			}
			if (deleted && SelectionWorld == world && !Selection.empty()) {
				std::vector<Entity> survivors(static_cast<const std::vector<Entity> &>(Selection));
				std::erase_if(survivors, [&](Entity selected) { return !store.Alive(selected); });
				ReplaceSelection(world, std::move(survivors));
				if (Selection.empty()) {
					ClearSelection();
				} else if (!store.Alive(SelectionAnchor)) {
					SelectionAnchor = NULL_ENTITY;
				}
			}
		});
		if (batch) {
			try {
				batch->Finish();
			} catch (...) {
				if (!deletionFailure) throw;
			}
		}
		if (deletionFailure) std::rethrow_exception(deletionFailure);
	}

	void Editor::DuplicateSelection() {
		DuplicateInstances(SelectionWorld, Selection);
	}

	void Editor::DuplicateInstances(WorldId world, const std::vector<Entity> &instances) {
		if (instances.empty() || !world.IsValid()) {
			return;
		}
		bool externalReady = true;
		Universe->Enter(world, [&](const Store &store) {
			const std::unordered_set<Entity> selected(instances.begin(), instances.end());
			for (OpenScript &tab : Scripts) {
				if (tab.World != world || !store.Alive(tab.Instance)) continue;
				for (Entity at = tab.Instance; at != NULL_ENTITY && store.Alive(at);
					 at = store.ParentOf(at)) {
					if (store.Has<engine::ecs::NotArchivable>(at)) break;
					if (!selected.contains(at)) continue;
					if (!RefreshExternalScript(tab, true) || tab.External.Conflict) externalReady = false;
					break;
				}
			}
		});
		if (!externalReady) {
			Say("resolve the external editor conflict before duplicating", LogLevel::Warning);
			return;
		}

		const std::vector<Entity> sources = instances;
		std::vector<Entity> copies;
		const bool authoritative = AuthorityOf(world) == EditAuthority::Authoritative;
		bool failedSource = false;
		std::optional<CommandLog::Batch> batch;
		if (Commands != nullptr) batch.emplace(*Commands, authoritative);

		Universe->Enter(world, [&](Store &store) {
			std::optional<engine::script::SourceCache> oldCache;
			bool savedCache = false;
			const std::unordered_set<Entity> selected(sources.begin(), sources.end());
			std::unordered_set<Entity> handled;
			for (const Entity source : sources) {
				if (!store.Alive(source) || !handled.insert(source).second) {
					continue;
				}
				bool selectedAncestor = false;
				for (Entity parent = store.ParentOf(source); parent != NULL_ENTITY;
					 parent = store.ParentOf(parent)) {
					// Cloning stops at this node, so a selected ancestor above it
					// will not include the selected source.
					if (store.Has<engine::ecs::NotArchivable>(parent)) break;
					if (selected.contains(parent)) {
						selectedAncestor = true;
						break;
					}
				}
				if (selectedAncestor) continue;

				std::unordered_map<Entity, Entity> cloned;
				const auto remember = [&](Entity original, Entity duplicate) {
					cloned.emplace(original, duplicate);
				};
				const Entity copy = authoritative ? store.CloneInstance(source, remember)
												  : store.ClonePredictedInstance(source, remember);
				if (copy == NULL_ENTITY) {
					continue;
				}

				// **`CloneInstance` leaves the copy parented nowhere**, which
				// is `:Clone()`'s contract and the right one for a script. An
				// editor means "beside the original", so the parent is applied
				// here rather than changed there.
				store.SetParent(copy, store.ParentOf(source));
				copies.push_back(copy);
				for (const OpenScript &tab : Scripts) {
					if (tab.World != world || !tab.Modified) continue;
					const auto found = cloned.find(tab.Instance);
					if (found == cloned.end()) continue;
					std::string current;
					bool readable = false;
					if (!ReadOpenedSource(
							store, tab.Instance, tab.Shader, tab.JavaScript, tab.Path, current, readable
						) ||
						!readable || !tab.SourceBaselineReadable || current != tab.SourceBaseline) {
						failedSource = true;
						break;
					}
					if (!savedCache) {
						if (const auto *cache = store.Resource<engine::script::SourceCache>())
							oldCache = *cache;
						savedCache = true;
					}
					Name path = tab.Path;
					const bool written =
						tab.Shader ? WriteSourceDocument(
										 store, found->second, SourceDocumentKind::Shader, path, tab.Text
									 )
								   : WriteProgramDocument(
										 store, found->second, tab.JavaScript, true, path, tab.Text
									 );
					if (!written) {
						failedSource = true;
						break;
					}
				}
				if (failedSource) break;
			}
			if (failedSource) {
				for (Entity copy : copies)
					store.DestroyInstance(copy);
				if (savedCache) {
					if (oldCache)
						store.SetResource(*oldCache);
					else
						store.RemoveResource<engine::script::SourceCache>();
				}
				copies.clear();
				return;
			}
			if (authoritative && Commands != nullptr) {
				for (Entity copy : copies) {
					Commands->RecordCreate(
						store, world, copy, "Duplicate " + std::string(Label(store.InstanceNameOf(copy)))
					);
				}
			}
		});
		if (failedSource) {
			Say("could not duplicate unsaved source; the source may have changed", LogLevel::Warning);
			return;
		}

		if (copies.empty()) {
			return;
		}
		if (authoritative) {
			MarkModified();
		}
		if (batch) batch->Finish();

		if (SelectionWorld == world && Selection == sources) {
			ClearRootSelection();
			ReplaceSelection(world, copies);
			SelectionAnchor = copies.front();
		}
	}

	// --- running --------------------------------------------------------------

	Editor::WorldRun *Editor::RunOf(WorldId world) {
		for (WorldRun &run : Runs) {
			if (run.World == world) {
				return &run;
			}
		}
		return nullptr;
	}

	const Editor::WorldRun *Editor::RunOf(WorldId world) const {
		for (const WorldRun &run : Runs) {
			if (run.World == world) {
				return &run;
			}
		}
		return nullptr;
	}

	RunMode Editor::ModeOf(WorldId world) const {
		const WorldRun *run = RunOf(world);
		return run != nullptr ? run->Mode : RunMode::Edit;
	}

	bool Editor::IsRunning(WorldId world) const {
		return RunOf(world) != nullptr;
	}

	bool Editor::IsActivelyRunning(WorldId world) const {
		if (const WorldRun *run = RunOf(world); run != nullptr) {
			return !run->Paused;
		}

		for (const WorldRun &run : Runs) {
			if (run.Paused) {
				continue;
			}
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && link->IsRunning() && link->ReplicaWorld() == world) {
					return true;
				}
			}
		}
		return false;
	}

	bool Editor::IsPaused(WorldId world) const {
		const WorldRun *run = RunOf(world);
		return run != nullptr && run->Paused;
	}

	const Editor::WorldRun *Editor::RunForReplica(WorldId world) const {
		if (!world.IsValid()) {
			return nullptr;
		}

		for (const WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && link->ReplicaWorld() == world) {
					return &run;
				}
			}
		}
		return nullptr;
	}

	bool Editor::IsReplicaWorld(WorldId world) const {
		return RunForReplica(world) != nullptr;
	}

	WorldId Editor::RunScope() {
		return VisualWorldOf(ViewportWorld(FocusedViewport));
	}

	WorldId Editor::VisualWorldOf(WorldId world) const {
		if (!world.IsValid()) {
			return world;
		}

		for (const WorldRun &run : Runs) {
			for (const std::unique_ptr<PlayLink> &link : run.Links) {
				if (link != nullptr && link->ReplicaWorld() == world) {
					return link->AuthorityWorld();
				}
			}
		}
		return world;
	}

	EditAuthority Editor::AuthorityOf(WorldId world) const {
		// **An authored scene that is not running is still `Authoritative`.**
		// There is no server to disagree with it, and the edit is kept by the
		// save file, which is the sense of the word an author has.
		return IsReplicaWorld(world) ? EditAuthority::ClientLocal : EditAuthority::Authoritative;
	}

	bool Editor::AnyRunning() const {
		return !Runs.empty();
	}

	void Editor::SyncWorldStates() {
		// **`Universe::Tick` advances every world it holds**, so "not running"
		// has to be spelled out to the universe rather than merely meant. A
		// scene left alone while another runs would settle its physics and fire
		// its heartbeats, which is running by any name an author would use.
		//
		// Edit worlds return to active after the last ordinary run. Factory
		// sessions keep authoring worlds suspended while advancing owned worlds.
		const bool anything = AnyRunning();

		for (const WorldId id : Universe->Worlds()) {
			if (Universe->IsRemote(id)) {
				continue;
			}

			// **A client view is part of its run, not a scene being left
			// alone.** It carries no simulation system, so keeping it active
			// costs a barrier and buys the thing that matters: it is presented
			// and drawn every frame, exactly like the world it is a view of. A
			// suspended one would still draw - `Present` does not consult the
			// state - which is worse than either alternative, because it would
			// be marked stopped in the Worlds panel while visibly running.
			const auto *session = FactoryHost != nullptr ? FactoryHost->Session() : nullptr;
			const auto name = Universe->NameOf(id).Text();
			const bool factoryWorld = session != nullptr && session->OwnsWorld(name);
			const bool factoryPaused = session != nullptr && session->AllSystemsPaused(name);
			const WorldRun *run = RunOf(id);
			const bool wanted =
				!factoryPaused &&
				(run != nullptr ? !run->Paused
								: factoryWorld || (session == nullptr && !anything) || IsReplicaWorld(id));
			Universe->SetState(
				id, wanted ? engine::world::WorldState::Active : engine::world::WorldState::Suspended
			);
		}
	}

	void Editor::PlayFromCamera(WorldId world) {
		if (Universe == nullptr || !world.IsValid() || IsRunning(world)) {
			return;
		}

		// The eye of the panel the button was pressed in, which is what "here"
		// means. The main viewport keeps its camera on the editor and the extras
		// keep theirs on their own state, which `ExtraAt` is the split for.
		const ViewportState *extra = ExtraAt(FocusedViewport);
		const engine::core::CFrame eye = extra != nullptr ? extra->Frame : CameraFrame;

		// **On the ground under the eye rather than at it.** A camera is flown
		// and is usually well above head height; spawning a character at the
		// lens drops it, which reads as the button missing. The pad sits at the
		// eye's horizontal position, and `LoadCharacter` puts the body on top of
		// the pad the way it does for any other spawn.
		engine::core::CFrame place;
		place.Position = engine::core::Vector3{eye.Position.X, eye.Position.Y, eye.Position.Z};

		Universe->Enter(world, [&](Store &store) {
			const Entity workspace = engine::scene::WorkspaceOf(store);
			if (workspace == NULL_ENTITY) {
				return;
			}

			// Reused rather than made afresh, so pressing this twenty times
			// leaves one pad. Found by name under the workspace, which is where
			// the last press put it.
			static const Name padName("PlayHere");
			Entity pad = NULL_ENTITY;
			store.EachDescendant(workspace, [&](Entity candidate) {
				if (pad == NULL_ENTITY && store.InstanceNameOf(candidate) == padName) {
					pad = candidate;
				}
			});

			if (pad == NULL_ENTITY) {
				pad = store.CreateInstance(engine::scene::SpawnLocationClass(), "PlayHere");
				if (pad == NULL_ENTITY) {
					return;
				}
				store.SetParent(pad, workspace);

				// **Not saved with the scene.** It is a thing the editor put in
				// the world to answer one press, not a thing the author placed -
				// and a `.agame` that came back with somebody's old Play Here
				// pad in it would be this button editing the file.
				store.Set(pad, engine::ecs::NotArchivable{});
			}

			store.Set(pad, engine::scene::Transform{place});

			if (auto *spawn = store.GetMutable<engine::scene::SpawnLocation>(pad); spawn != nullptr) {
				spawn->Enabled = true;
				spawn->Neutral = true;
				spawn->Forced = true;
			}
		});

		SetRunMode(world, RunMode::Play);
		Say("playing from the camera");
	}

	void Editor::ApplyPendingRunActions() {
		if (ApplyingRunActions || WorldLifecycleBlocked() || ShutdownPending || PendingRuns.empty()) return;
		// Keep this pass separate so callbacks can queue work for the next one.
		ReadyRuns.swap(PendingRuns);
		ApplyingRunActions = true;
		struct DrainScope {
			std::deque<PendingRunAction> &Ready;
			uint64_t &Active;
			bool &Applying;
			~DrainScope() {
				Ready.clear();
				Active = 0;
				Applying = false;
			}
		} draining{ReadyRuns, ActiveClientRemoval, ApplyingRunActions};
		while (!ReadyRuns.empty()) {
			if (ShutdownPending) return;
			const PendingRunAction action = ReadyRuns.front();
			ReadyRuns.pop_front();
			ActiveClientRemoval = action.Client == PendingClientAction::Remove ? action.ClientIdentity : 0;
			if (action.All) {
				EndAllRuns();
			} else if (action.Client != PendingClientAction::None && action.ClientIdentity != 0) {
				for (WorldRun &run : Runs) {
					auto at = std::find_if(run.Links.begin(), run.Links.end(), [&](const auto &link) {
						return link != nullptr && link->ReplicaIdentity() == action.ClientIdentity;
					});
					if (at == run.Links.end()) continue;
					PlayLink &link = **at;
					if (link.IsRunning() && link.ReplicaWorld() == action.World) {
						if (action.Client == PendingClientAction::Remove) {
							(void)RemovePlayer(action.World);
						} else {
							StopPlayLink(link);
						}
					} else if (!link.IsRunning() && action.Client == PendingClientAction::Remove) {
						run.Links.erase(at);
						Say("a client left");
						SyncWorldStates();
					}
					break;
				}
			} else if (Universe != nullptr && Universe->NameOf(action.World).IsValid()) {
				SetRunMode(action.World, action.Mode);
			}
		}
	}

	void Editor::QueueRunOnce(WorldId world, RunMode mode) {
		const bool queued =
			std::any_of(PendingRuns.begin(), PendingRuns.end(), [&](const PendingRunAction &action) {
				return !action.All && action.Client == PendingClientAction::None && action.World == world &&
					   action.Mode == mode;
			});
		if (!queued) PendingRuns.push_back({world, mode, false});
	}

	void Editor::SetRunMode(WorldId world, RunMode mode) {
		if (!world.IsValid()) {
			return;
		}
		if (WorldLifecycleBlocked()) {
			PendingRuns.push_back({world, mode, false});
			return;
		}
		if (ModeOf(world) == mode) {
			return;
		}

		const Name name = Universe->NameOf(world);
		const std::string label = name.IsValid() ? std::string(Label(name)) : std::string("that scene");
		if (IsReplicaWorld(world)) {
			Say("'" + label + "' is a Play client view; run or stop the scene it shows", LogLevel::Warning);
			return;
		}

		// **Stopped first, whatever the destination.** Switching a running world
		// from Run to Play is a restore followed by a start, not a mode swapped
		// underneath a live VM - the scripts have already changed the scene and
		// the author's content is in the snapshot.
		if (IsRunning(world)) {
			EndRun(world);
			// A stop that has to wait for input retirement leaves the run live
			// and queues itself; the requested mode follows it rather than
			// starting a second run on top of the first.
			if (IsRunning(world)) {
				if (mode != RunMode::Edit) QueueRunOnce(world, mode);
				return;
			}
		}

		if (mode == RunMode::Edit) {
			// Collected first, because ending a run takes it out of the list.
			std::vector<WorldId> partners;
			for (const WorldRun &run : Runs)
				if (run.With == world) partners.push_back(run.World);
			for (const WorldId partner : partners)
				SetRunMode(partner, RunMode::Edit);
			Say("stopped '" + label + "' - the scene is back as it was");
			SyncWorldStates();
			return;
		}

		if (!BeginRun(world, mode)) {
			Say("could not start '" + label + "': the scene would not snapshot", LogLevel::Error);
			return;
		}

		// **A run nobody can see is the commonest way to think Play is
		// broken.** Every viewport can be closed - a panel shut from its title
		// bar stays shut - so pressing Play with none open started a server and
		// a client and drew nothing, with only the status line to say anything
		// had happened.
		//
		// `ShowWorldInViewport` is the same call the Live Instances "View"
		// button makes: it reopens the main panel or takes a free one, and only
		// makes a new one when every panel is spoken for.
		//
		// **A panel that is open already is not brought forward.** Its tab may be
		// behind a tool somebody is reading, and starting a run may not take that
		// place. One in view gets the keyboard back from the toolbar.
		//
		// After `BeginRun` rather than before, because a run that would not
		// snapshot returns above and should not rearrange anybody's panels on
		// its way out.
		size_t showing = NO_VIEWPORT;
		for (size_t index = 0; index <= Extras.size() && showing == NO_VIEWPORT; index++)
			if (ViewportOpen(index) && ViewportWorld(index) == world) showing = index;
		if (showing == NO_VIEWPORT) {
			(void)ShowWorldInViewport(world);
		} else if (detail::PanelInFront(ImGui::FindWindowByName(ViewportIdentity(showing)))) {
			ImGui::SetWindowFocus(ViewportIdentity(showing));
		}

		Say(std::string(Describe(mode)) + " started in '" + label + "'");
		RunDemoPartners(world);
	}

	void Editor::RunDemoPartners(WorldId world) {
		if (const WorldRun *run = RunOf(world); run == nullptr || run->With.IsValid()) return;
		for (const std::string &name : engine::examples::DemoWorldsBeside(Label(Universe->NameOf(world)))) {
			const WorldId partner = Universe->Find(Name(name));
			if (!partner.IsValid() || IsRunning(partner) || !BeginRun(partner, RunMode::Server)) continue;
			RunOf(partner)->With = world;
			SyncWorldStates();
			Say("'" + name + "' runs with it");
		}
	}

	bool Editor::BeginRun(WorldId world, RunMode mode) {
		if (Universe == nullptr || WorldLifecycleBlocked() || !world.IsValid() || Universe->IsRemote(world)) {
			return false;
		}
		// A Play replica already carries its client runtime and heartbeat. A second
		// run inside it would register a duplicate system and abort the editor.
		if (IsReplicaWorld(world)) {
			return false;
		}
		ENGINE_PROFILE_CAT("start run", engine::core::ProfileCategory::Simulation);
		// Undo names what the stroke changed in the store the run replaces.
		EndMaskStroke(true);

		// **Script buffers first, and the order is the whole point.** What is
		// on screen has to be in the world before the snapshot is taken -
		// otherwise Stop restores a scene from *before* the author's code was
		// filed, and pressing Play deletes whatever they had just typed. That is
		// not a subtle failure and it is not recoverable; it was the first thing
		// this function got wrong.
		//
		// Only this world's tabs: another scene's unsaved edits are not part of
		// this run and flushing them would file code the author had not finished.
		for (OpenScript &tab : Scripts) {
			if (tab.World != world) continue;
			if (!RefreshExternalScript(tab, true) || tab.External.Conflict) return false;
			if (tab.Modified && !SaveScriptTab(tab)) return false;
		}

		// **The snapshot Stop restores, as a world document.** Roblox's model,
		// and the part people forget: pressing Play must not leave an author's
		// scene as whatever their scripts made of it.
		//
		// `WriteWorldDocument` rather than `Universe::Save`, because the
		// universe snapshot is *every* world at once - which is exactly what
		// made Stop restore scenes nobody had run. This is the same call
		// Duplicate and Rename already make.
		// Remembered before the snapshot, which does not carry it, so Stop's
		// restore and every Play client get the project's folder back.
		HandSourceRoot(world, world);

		std::string error;
		std::vector<engine::game::InstanceDocumentIdentity> snapshotIdentities;
		std::string document;
		{
			ENGINE_PROFILE_CAT("snapshot world", engine::core::ProfileCategory::ECS);
			document = engine::game::WriteWorldDocument(*Universe, world, error, &snapshotIdentities);
		}
		if (document.empty()) {
			// A world holding a component with no serialisation cannot be
			// written, and starting anyway would mean a Stop that cannot put the
			// scene back. Refusing to start is the honest failure.
			ENGINE_ERROR("snapshot of world for run: {}", error);
			return false;
		}
		std::vector<engine::game::InstanceDocumentIdentity> snapshotHandles = snapshotIdentities;
		Universe->Enter(world, [&](Store &store) {
			std::erase_if(snapshotIdentities, [&](const auto &identity) {
				return !SourceDocumentKindOf(store, identity.Instance).has_value();
			});
		});

		engine::script::RuntimeLimits limits;
		limits.Compute = Renderer.ComputeForWorld(std::string(Universe->NameOf(world).Text()));
		limits.NodeGraphs = client::PipelineGraphHost(RenderingProfiles);
		limits.ProfileSources = ShowScriptProfile;
		Settings.ScriptAccess.Allow(limits);
		// **The authority is a server and nothing else, in Play as in Run.**
		// Play's clients are replicas with runtimes of their own
		// (`SpawnPlayer`), which run every `LocalScript` a client should; a
		// client role here would also run each unowned one (in `Lighting`,
		// `Workspace`, `ReplicatedFirst`) on the server, where `LocalPlayer`
		// is nil, as Roblox never does.
		limits.Role.Server = true;
		limits.Role.Client = false;

		// Only the Studio sets this, here and for Play's clients in
		// `PlayLink.cpp`: editor-only behaviour must never appear in a shipped
		// game because a default was optimistic.
		limits.Role.Studio = true;

		WorldRun run;
		run.World = world;
		run.Mode = mode;
		std::string failure;

		// Reuse the world camera; mint a fallback for legacy worlds without one.
		const ViewportCameraPose runtimePose = DefaultViewportCamera();
		std::optional<engine::scene::ActiveCamera> previousCamera;
		Entity createdCamera = NULL_ENTITY;
		Universe->Enter(world, [&](Store &store) {
			const Entity existing = RuntimeCameraOf(store);
			if (existing != NULL_ENTITY) return;
			if (const auto *active = store.Resource<engine::scene::ActiveCamera>()) previousCamera = *active;
			createdCamera = CreateRuntimeCamera(store, runtimePose);
			if (createdCamera == NULL_ENTITY) {
				failure = "could not create the server runtime camera";
			}
		});
		if (!failure.empty()) {
			ENGINE_ERROR("play: {}", failure);
			return false;
		}

		// A run always starts running. Carrying a pause across Stop and Play
		// would be a game that came up frozen for a reason nobody could see.
		run.Paused = false;
		run.Snapshot = std::move(document);
		run.SnapshotIdentities = std::move(snapshotIdentities);
		run.SnapshotHandles = std::move(snapshotHandles);
		std::unordered_map<Entity, uint32_t> snapshotIds;
		snapshotIds.reserve(run.SnapshotIdentities.size());
		for (const auto &identity : run.SnapshotIdentities)
			snapshotIds.emplace(identity.Instance, identity.LocalId);
		for (const OpenScript &tab : Scripts) {
			if (tab.World != world) continue;
			const auto found = snapshotIds.find(tab.Instance);
			if (found != snapshotIds.end())
				run.SnapshotTabs.push_back({tab.WindowWorld, tab.WindowInstance, found->second});
		}

		// **Through `game::StartWorldScripts`, which is the same call a
		// dedicated server makes.** What "running a game" means has to be one
		// function or the studio's Play and the server's hosting drift - and the
		// first thing to drift would be the heartbeat's delta.
		const double scriptTickRate = Universe->SettingsOf(world).ScriptTickRate;
		{
			ENGINE_PROFILE_CAT("start world scripts", engine::core::ProfileCategory::Script);
			Universe->Enter(world, [&](Store &store, Scheduler &systems) {
				run.Runtime = engine::game::StartWorldScripts(
					store, systems, limits, failure, &Breakpoints, scriptTickRate
				);
			});
		}

		if (!failure.empty()) {
			Say("script error: " + failure, LogLevel::Error);
		}
		if (!run.Runtime) {
			if (createdCamera != NULL_ENTITY) {
				Universe->Enter(world, [&](Store &store) {
					store.DestroyInstance(createdCamera);
					if (previousCamera)
						store.SetResource(*previousCamera);
					else
						store.RemoveResource<engine::scene::ActiveCamera>();
				});
			}
			return false;
		}
		// Stop replaces this world's Store, so its earlier commands cannot keep
		// their entity handles. Forget keeps history that does not depend on it.
		if (Commands != nullptr) {
			Commands->Forget(world);
			for (OpenScript &tab : Scripts)
				if (tab.World == world) tab.RecoveryId = {};
			for (const auto &identity : run.SnapshotIdentities)
				run.SnapshotScripts.push_back({Commands->Track(world, identity.Instance), identity.LocalId});
		}
		TrackScriptTabs();

		Runs.push_back(std::move(run));
		StartPlaytestPlugins(world, PluginRunTarget::PlaytestServer);

		// **The client half, and only for Play.** Run is a dedicated server:
		// there is no client in the process, so there is nothing to replicate to
		// and a replica world would be a view of nobody. Play is both halves,
		// which this is what makes true.
		//
		// **After the run is recorded, because `SpawnPlayer` finds the run by
		// world.** That ordering is not incidental - it is what makes the Play
		// path and the Spawn Player button the same path, so there is one place
		// that admits somebody and one place that can be wrong about it.
		//
		// **Started after the scripts**, so the join snapshot describes a world
		// that has been built rather than an empty one. It would converge either
		// way - the snapshot is re-sent until it is acknowledged - but a client
		// view that opens blank and fills in reads as a bug in the link.
		//
		// **One client by default, and an explicit count when comparing clients.**
		// Each requested client takes a real replica and a viewport split, so the
		// common Play path stays legible while `--play-clients` can grow the same
		// run to expose clients that disagree.
		if (mode == RunMode::Play) {
			for (int client = 0; client < PlayClients; client++) {
				if (!SpawnPlayer(world)) {
					// Whatever refused the first one refuses them all, and four
					// copies of one warning is a log nobody reads.
					break;
				}
			}
			if (const WorldRun *started = RunOf(world); started != nullptr && !started->Links.empty())
				State->PlayedWorldToFocus = started->Links.front()->ReplicaWorld();
		}

		// **The player goes to the first world started.** A run whose player was
		// nowhere would have the lifecycle close scenes before anybody had
		// pressed anything; one that moved the player on every start would
		// teleport them out of the scene they were watching.
		if (Runs.size() == 1 || !PlayerWorld.IsValid()) {
			PlayerWorld = world;
			Lives.clear();
		}

		SyncWorldStates();
		return true;
	}

	engine::render::ShaderEdits Editor::ShaderEditsNow() const {
		return Settings.Headless || FactoryHost != nullptr || !Settings.Capture.empty()
				   ? engine::render::ShaderEdits::Finish
				   : engine::render::ShaderEdits::Behind;
	}

	void Editor::ReleaseWorldPresentation(WorldId world) {
		if (PortalImages) {
			PortalImages->RemoveWorld(world);
		}
		if (Universe == nullptr || !world.IsValid()) return;
		Renderer.ForgetWorld(world.Index, Universe->NameOf(world));
		// The world's shader modules; its name may come back with new text.
		if (const engine::core::Name owner = Universe->NameOf(world); owner.IsValid())
			(void)Shaders.DropOwner(owner);
	}

	void Editor::ForgetWorldViewportCameras(WorldId world) {
		CameraMemory.Forget(world);
		for (ViewportState &viewport : Extras)
			viewport.CameraMemory.Forget(world);
	}

	void Editor::ReleaseWorldResidency(WorldId world) {
		if (Universe == nullptr || !world.IsValid()) return;
		GalleryScanned = false;
		if (Dragging.Axis >= 0 && Dragging.World == world) CancelGizmoDrag();
		if (SurfaceDragging.Active && SurfaceDragging.World == world) CancelSurfaceDrag();
		if (State->SurfaceMasks.Stroke.World == world) State->SurfaceMasks.Stroke = {};
		if (GuiDragging.World == world || PendingGuiEdit.World == world) CancelGuiDrag();
		if (CommandWorld == world) {
			CommandHost.Vm.reset();
			CommandHost.Surface.reset();
			CommandWorld = {};
		}
		ForgetWorldEditingState(world);
		ReleaseWorldPresentation(world);
		uint64_t identity = 0;
		Universe->Enter(world, [&](Store &store) {
			store.RemoveResource<engine::effects::ParticleSystem>();
			identity = store.Identity();
		});
		ForgetEditableUploads(identity);
		// Meshes, pictures, graphs and shaders filed under the world's name. Nothing else
		// frees them, and a Play client's world is a new one on every Play.
		Renderer.DropContentOwner(Universe->NameOf(world));
	}

	void Editor::ForgetEditableUploads(uint64_t identity) {
		if (identity == 0) return;
		EditableMeshes.ForgetWorld(identity);
		EditableImages.ForgetWorld(identity);
		if (const auto cameras = State->RenderCameras.find(identity); cameras != State->RenderCameras.end()) {
			cameras->second.Clear(Renderer);
			State->RenderCameras.erase(cameras);
		}
	}

	void Editor::ForgetWorldEditingState(WorldId world) {
		if (!world.IsValid()) return;
		CancelPendingAuthoringActions(world);
		if (Dragging.World == world) Dragging = GizmoDrag{};
		if (SurfaceDragging.World == world) SurfaceDragging = SurfaceGrab{};
		// A rebuilt Store can reuse both world and entity indices. Forget state
		// tied to the old Store even when the viewport retains the same WorldId.
		if (SelectionWorld == world) {
			ClearSelection();
		}
		if (GuiDragging.World == world) GuiDragging = {};
		if (PendingGuiEdit.World == world) PendingGuiEdit = {};
		if (SurfaceGesture.World == world) SurfaceGesture = {};
		if (PendingInsert.World == world) PendingInsert = {};
		if (PendingDuplicate.World == world) PendingDuplicate = {};
		if (PendingDelete.World == world) PendingDelete = {};
		if (PendingReparent.World == world) PendingReparent = {};
		if (PendingRenameInstance.World == world) PendingRenameInstance = {};
		if (RenamingWorld == world) {
			RenamingWorld = {};
			AskingRenameWorld = false;
		}
		if (PendingRenameWorld == world) {
			PendingRenameWorld = {};
			PendingRenameTo.clear();
		}
		if (PendingRenameStartWorld == world) {
			PendingRenameStartWorld = {};
			PendingRenameStart = NULL_ENTITY;
		}
		if (RenameInstanceWorld == world) {
			RenameInstanceWorld = {};
			Renaming = NULL_ENTITY;
			RenameFocus = false;
		}
		if (PendingMove.Source == world || PendingMove.Target == world) PendingMove = {};
		if (PendingOpenScript.World == world) PendingOpenScript = {};
		if (PendingRemoveWorld == world) PendingRemoveWorld = {};
		if (PendingActivate == world) PendingActivate = {};
		if (PendingDuplicateWorld == world) PendingDuplicateWorld = {};
		if (PendingTeleport == world) PendingTeleport = {};
		if (PendingWorldState == world) PendingWorldState = {};
		if (PendingLookThroughWorld == world) {
			PendingLookThrough = NULL_ENTITY;
			PendingLookThroughPrevious = NULL_ENTITY;
			PendingLookThroughWorld = {};
			PendingLookThroughTitle.clear();
			PendingLookThroughSet = false;
		}
		if (PendingZoomWorld == world) {
			PendingZoomWorld = {};
			PendingZoomTo = NULL_ENTITY;
		}
		if (PendingZoomSelectionWorld == world) {
			PendingZoomSelectionWorld = {};
			PendingZoomSelection.clear();
		}
		std::erase(PendingFrame, world);
		for (size_t index = 0; index < Overlays.size(); ++index) {
			const bool showing = ViewportWorld(index) == world;
			const bool routing = GuiRouterWorlds[index] == world;
			const bool presented = Overlays[index].PresentedWorld == world;
			if (showing) {
				if (index == 0) {
					FollowCamera = NULL_ENTITY;
					ViewportActive = false;
					ViewportPanning = false;
				} else if (ViewportState *viewport = ExtraAt(index)) {
					viewport->Follow = NULL_ENTITY;
					viewport->Active = false;
					viewport->Panning = false;
				}
				if (PendingPick.Wanted && PendingPick.Viewport == index) PendingPick = {};
				if (PendingCursor.Wanted && PendingCursor.Viewport == index) PendingCursor = {};
				if (BoxSelection.Active && BoxSelection.Viewport == index) BoxSelection = {};
				if (PendingLookThroughSet && PendingLookThroughViewport == index) {
					PendingLookThrough = NULL_ENTITY;
					PendingLookThroughPrevious = NULL_ENTITY;
					PendingLookThroughWorld = {};
					PendingLookThroughTitle.clear();
					PendingLookThroughSet = false;
				}
			}
			if (showing || routing) {
				GuiRouters[index].Forget();
				AdornmentRouters[index].Forget();
				GuiRouterWorlds[index] = {};
				GuiLists[index] = {};
			}
			if (showing || routing || presented) {
				Overlays[index].Presented = false;
				Overlays[index].PresentedWorld = {};
				ViewportPresentations[index].Reset();
				ViewportParticleVisibility[index] = {};
			}
		}
		for (ViewerCamera &viewer : Viewers) {
			if (viewer.World == world) viewer = {};
		}
	}

	void Editor::StopPlayLink(PlayLink &link) {
		if (!link.IsRunning()) {
			return;
		}
		const bool safeShutdown =
			ShutdownInProgress &&
			(Universe == nullptr || (!Universe->IsEntering() && !Universe->TickInFlight())) &&
			!HistoryActionInProgress() && DeleteActionDepth == 0 && PluginUseDepth == 0 &&
			PluginWidgetDrawDepth == 0;
		if (WorldLifecycleBlocked() && !safeShutdown) {
			const WorldId replica = link.ReplicaWorld();
			for (const WorldRun &run : Runs) {
				for (const std::unique_ptr<PlayLink> &owned : run.Links) {
					if (owned.get() == &link) {
						PendingRuns.push_back(
							{replica, RunMode::Edit, false, PendingClientAction::Stop, link.ReplicaIdentity()}
						);
						return;
					}
				}
			}
			Say("cannot stop an unowned client during an editor callback", LogLevel::Warning);
			return;
		}

		const WorldId replica = link.ReplicaWorld();
		KeepHistory(replica, link.ReplicaRuntime().get());
		RetireWorldGuiInput(replica);
		CloseClientViewports(replica);
		StopPlaytestPlugins(replica);
		DetachStudioPlugins(replica);
		ReleaseWorldResidency(replica);
		link.Stop(*Universe);
		if (!Universe->NameOf(replica).IsValid()) ForgetWorldViewportCameras(replica);
	}

	void Editor::CloseClientViewports(WorldId replica) {
		bool closed = false;
		for (ViewportState &view : Extras) {
			if (view.World != replica) {
				continue;
			}

			closed = closed || view.Open;
			view.Open = false;
			view.HiddenByViewMenu = false;
			view.World = WorldId{};
			view.Follow = engine::ecs::NULL_ENTITY;
			view.SplitBeside = 0;
			view.TabBeside = 0;
			// The next world shown here has not been asked to be flat.
			view.Flatness = {};
		}

		// Whoever closed the main panel to watch the client is left with no view of
		// anything, and the tool beside it grows over the whole window.
		if (closed &&
			std::none_of(Extras.begin(), Extras.end(), [](const ViewportState &view) { return view.Open; })) {
			ShowViewport = true;
		}
	}

	void Editor::EndRun(WorldId world) {
		const bool safeShutdown =
			ShutdownInProgress &&
			(Universe == nullptr || (!Universe->IsEntering() && !Universe->TickInFlight())) &&
			!HistoryActionInProgress() && DeleteActionDepth == 0 && PluginUseDepth == 0 &&
			PluginWidgetDrawDepth == 0;
		if (WorldLifecycleBlocked() && !safeShutdown) {
			Say("cannot stop a run during an editor callback", LogLevel::Warning);
			return;
		}
		WorldRun *record = RunOf(world);
		if (record == nullptr) {
			return;
		}
		ENGINE_PROFILE_CAT("stop run", engine::core::ProfileCategory::Simulation);

		RetireWorldGuiInput(world);
		for (const WorldRun &candidate : Runs)
			for (const auto &link : candidate.Links)
				if (link && link->IsRunning() &&
					(candidate.World == world || link->AuthorityWorld() == world))
					RetireWorldGuiInput(link->ReplicaWorld());

		// **The client view goes first of all.** It owns a world in this same
		// universe, and every viewport, the worlds panel and the lifecycle ask
		// `IsReplicaWorld` about it - so a link left alive across the restore
		// below would have each of them answering about a world that is being
		// rebuilt underneath them. It also holds no reference to the authority's
		// store, which is why it can go before the runtime rather than after.
		for (const std::unique_ptr<PlayLink> &link : record->Links) {
			if (link == nullptr) {
				continue;
			}
			// Any viewport pinned to the client view closes before the world under
			// it disappears. Otherwise the generated split would remain open and
			// silently fall back to the server world.
			const WorldId replica = link->ReplicaWorld();
			CloseClientViewports(replica);
			StopPlayLink(*link);
		}
		record->Links.clear();
		StopPlaytestPlugins(world);

		// **And every client that is *playing* this world, whoever owns it.**
		// A `PlayLink` belongs to the run an author pressed Play on and keeps
		// that home for its whole life, but the world it plays moves: walk a
		// character through a portal and `FollowTeleports` re-homes the link to
		// the destination, in the same run. After one crossing the two disagree
		// - `Claimed` above says the same thing from the other end - so the loop
		// above, which reads the *run's* list, stops the clients that arrived
		// from here and not the ones that arrived *at* here.
		//
		// What that looked like is the report it came from: stop the server and
		// its client stays open, watching a world that is about to be destroyed
		// and rebuilt underneath it, listed in the instances panel under some
		// other run and named after a scene it left. The lifecycle then had a
		// live replica of a dead authority, which is the one arrangement none of
		// `IsReplicaWorld`'s callers can answer for.
		//
		// **Before the destroy, exactly like the loop above**, and by authority
		// world rather than by run because that is the fact that decides whether
		// a client survives this call.
		for (WorldRun &other : Runs) {
			if (other.World == world) {
				continue;
			}

			for (auto link = other.Links.begin(); link != other.Links.end();) {
				if (*link == nullptr || !(*link)->IsRunning() || (*link)->AuthorityWorld() != world) {
					++link;
					continue;
				}

				const WorldId replica = (*link)->ReplicaWorld();
				CloseClientViewports(replica);
				StopPlayLink(**link);
				link = other.Links.erase(link);
			}
		}

		// **The runtime goes before the restore.** It holds a `Store &` and the
		// store is the universe's; the world is about to be destroyed, so a
		// runtime still alive across it holds a reference to freed storage.
		const std::string document = std::move(record->Snapshot);
		const auto snapshotIdentities = std::move(record->SnapshotIdentities);
		const auto snapshotScripts = std::move(record->SnapshotScripts);
		const auto snapshotTabs = std::move(record->SnapshotTabs);
		const auto snapshotHandles = std::move(record->SnapshotHandles);
		KeepHistory(world, record->Runtime.get());
		record->Runtime.reset();

		Runs.erase(
			std::remove_if(
				Runs.begin(), Runs.end(), [world](const WorldRun &run) { return run.World == world; }
			),
			Runs.end()
		);
		// **The player leaves with the run that admitted them.** A stopped world
		// has no clients, so keeping the token there would label it "(player)"
		// with nobody in it. With nothing left running there is no player at
		// all; the next `BeginRun` places one again.
		if (PlayerWorld == world || Runs.empty()) {
			PlayerWorld = {};
		}
		if (Runs.empty()) {
			Lives.clear();
		}

		if (document.empty()) {
			SyncWorldStates();
			return;
		}

		// The snapshot's local IDs distinguish same-named scripts and shared paths.
		struct ScriptTabLocator {
			size_t Index = 0;
			uint32_t LocalId = 0;
		};
		std::unordered_map<Entity, uint32_t> snapshotByEntity;
		snapshotByEntity.reserve(snapshotIdentities.size());
		for (const auto &identity : snapshotIdentities)
			snapshotByEntity.emplace(identity.Instance, identity.LocalId);
		std::unordered_map<uint64_t, uint32_t> snapshotByTracked;
		snapshotByTracked.reserve(snapshotScripts.size());
		for (const auto &script : snapshotScripts)
			if (script.Tracked) snapshotByTracked.emplace(script.Tracked.Value, script.LocalId);
		std::vector<ScriptTabLocator> scriptTabs;
		for (size_t index = 0; index < Scripts.size(); index++) {
			if (Scripts[index].World != world) {
				continue;
			}
			ScriptTabLocator locator;
			locator.Index = index;
			const OpenScript &tab = Scripts[index];
			const auto tracked = snapshotByTracked.find(tab.RecoveryId.Value);
			const auto tabFound =
				std::find_if(snapshotTabs.begin(), snapshotTabs.end(), [&](const auto &saved) {
					return saved.WindowWorld == tab.WindowWorld && saved.WindowInstance == tab.WindowInstance;
				});
			if (tracked != snapshotByTracked.end()) {
				locator.LocalId = tracked->second;
			} else if (tabFound != snapshotTabs.end()) {
				locator.LocalId = tabFound->LocalId;
			} else if (const auto found = snapshotByEntity.find(tab.Instance);
					   found != snapshotByEntity.end()) {
				locator.LocalId = found->second;
			}
			scriptTabs.push_back(locator);
		}
		for (const ScriptTabLocator &locator : scriptTabs) {
			Scripts[locator.Index].Instance = NULL_ENTITY;
		}

		const Name name = Universe->NameOf(world);
		const bool wasActive = world == Active;

		// Stop destroys the world below, so drop its renderer-owned residency
		// before the handle disappears. Shared content tables stay alive for
		// other worlds; only instance and particle buffers are world-local.
		ReleaseWorldResidency(world);

		// Studio plugin VMs borrow the active Store, and their Unloading
		// handlers read it. Unload them while that Store is still alive; the
		// LoadPlugins calls below start them again against the restored world.
		DetachStudioPlugins(world);

		// **Every instance alive now gets its own handle back.** A handle held
		// from before Play, by a tool or an MCP client, then names the same
		// instance after Stop, and the lineage keeps every other handle the
		// run's store issued from naming anything the restored store mints.
		// An instance the run destroyed comes back under a new handle, because
		// its index may have been reissued and that later handle is the next
		// one its own index would issue.
		engine::game::WorldDocumentRestore restore;
		Universe->Enter(world, [&](Store &store) {
			restore.Previous = store.Lineage();
			for (const auto &identity : snapshotHandles)
				if (store.Alive(identity.Instance)) restore.Keep.push_back(identity);
		});

		// **Destroyed and rebuilt, because `ReadWorldDocument` creates a scene
		// rather than restoring into one.** `Universe::Adopt` reuses the hole a
		// destroy leaves, so the handle survives and a viewport pinned to this
		// world still points at it - the same trick `RenameWorld` depends on.
		Universe->Destroy(world);

		// **This scene's undo history goes with it, and only this scene's.** A
		// running world can still be manipulated - the gizmo and the explorer
		// both work during a play test on purpose - so edits are recorded during
		// the run, and the destroy above has just invalidated every handle they
		// name. Here rather than after the restore because the failure path
		// below returns without one, and those commands are just as dead.
		// See `CommandLog::Forget`.
		if (Commands != nullptr) {
			Commands->Forget(world);
		}

		std::string error;
		std::vector<engine::game::InstanceDocumentIdentity> restoredIdentities;
		const WorldId restored =
			engine::game::ReadWorldDocument(*Universe, document, name, error, &restoredIdentities, &restore);
		if (!restored.IsValid()) {
			if (!Universe->NameOf(world).IsValid()) ForgetWorldViewportCameras(world);
			// The world is gone and the replacement was refused. Loud, because
			// an author whose scene disappeared needs to know it was this and
			// not something they did.
			Say("the scene was lost while stopping it: " + error, LogLevel::Error);
			InstanceCounts.clear();
			ClearSelection();
			Active = Universe->Worlds().empty() ? WorldId{} : Universe->Worlds().front();
			SelectionWorld = Active;
			LoadPlugins();
			SyncWorldStates();
			return;
		}

		// The scheduler went with the world, so the presentation systems have to
		// be installed again. A restored world with no draw list renders as an
		// empty frame, which reads as Stop having broken the renderer.
		// **`PrepareWorld` rather than the presentation alone, which is what
		// this used to do.** A world restored by Stop went back without services
		// - every other path installs them - so it was the one world in the
		// program where `game:GetService` could fail.
		PrepareWorldIn(restored);

		std::unordered_map<uint32_t, Entity> restoredById;
		restoredById.reserve(restoredIdentities.size());
		for (const auto &identity : restoredIdentities)
			restoredById.emplace(identity.LocalId, identity.Instance);
		for (const ScriptTabLocator &locator : scriptTabs) {
			OpenScript &tab = Scripts[locator.Index];
			tab.World = restored;
			tab.RecoveryId = {};
			const auto found = restoredById.find(locator.LocalId);
			if (found == restoredById.end()) continue;
			tab.Instance = found->second;
			if (Commands != nullptr) tab.RecoveryId = Commands->Track(restored, found->second);
		}

		// **Everything that held the old handle, repointed.** `Adopt` normally
		// hands back the same slot, but nothing promises it - and a viewport
		// pinned to a stale id draws nothing with no way to say why.
		if (wasActive) {
			Active = restored;
		}
		for (ViewportState &viewport : Extras) {
			if (viewport.World == world) {
				viewport.World = restored;
			}
		}

		InstanceCounts.clear();

		// Instances alive at Stop keep their handles, but a selection may name
		// one the run made, which the restore does not bring back.
		if (SelectionWorld == world || !SelectionWorld.IsValid()) {
			SelectionWorld = Active;
			ClearSelection();
		}
		Trees.clear();
		if (wasActive) {
			// Studio plugin VMs borrow the active Store. Stop rebuilt that Store,
			// so every native context and script VM must be rebound before the
			// next frame can beat it.
			LoadPlugins();
		}

		SyncWorldStates();
	}

	void Editor::EndAllRuns() {
		if (WorldLifecycleBlocked() && !ShutdownInProgress) {
			PendingRuns.push_back({{}, RunMode::Edit, true});
			return;
		}
		// By value and from the front, because `EndRun` erases from `Runs`.
		while (!Runs.empty()) {
			const WorldId world = Runs.front().World;
			EndRun(world);
			if (RunOf(world) != nullptr) return;
		}
	}

	// --- scripts ---------------------------------------------------------------
	uint64_t Editor::AllocateFactoryTabIdentity() {
		for (;;) {
			const uint64_t identity = NextFactoryTabIdentity++;
			if (identity == 0) continue;
			if (std::none_of(Scripts.begin(), Scripts.end(), [identity](const OpenScript &tab) {
					return tab.FactoryTabIdentity == identity;
				}))
				return identity;
		}
	}

	namespace {
		// The byte offset where 1-based `line` starts, clamped to the text.
		int LineOffset(std::string_view text, int line) {
			size_t at = 0;
			for (int current = 1; current < line; current++) {
				const size_t next = text.find('\n', at);
				if (next == std::string_view::npos) break;
				at = next + 1;
			}
			return static_cast<int>(at);
		}
	}

	void Editor::OpenScriptTab(WorldId world, Entity instance, int line) {
		for (size_t index = 0; index < Scripts.size(); index++) {
			if (Scripts[index].World == world && Scripts[index].Instance == instance) {
				ActiveScript = static_cast<int>(index);
				FocusScripts = 4;
				if (line > 0) Scripts[index].Edit.MoveCaretTo = LineOffset(Scripts[index].Text, line);
				return;
			}
		}

		OpenScript tab;
		tab.World = world;
		tab.Instance = instance;
		tab.WindowWorld = world;
		tab.WindowInstance = instance;
		// A surviving tab can keep an old world index after a factory swap.
		const auto windowUsed = [&](WorldId candidate) {
			return std::any_of(Scripts.begin(), Scripts.end(), [&](const OpenScript &open) {
				return open.WindowWorld == candidate && open.WindowInstance == instance;
			});
		};
		if (windowUsed(tab.WindowWorld)) {
			for (uint32_t index = 0;; ++index) {
				const WorldId candidate{index};
				if (!windowUsed(candidate)) {
					tab.WindowWorld = candidate;
					break;
				}
			}
		}

		bool opened = false;
		Universe->Enter(world, [&](Store &store) {
			if (const auto kind = SourceDocumentKindOf(store, instance)) {
				tab.Shader = *kind == SourceDocumentKind::Shader;
				tab.JavaScript = !tab.Shader && engine::script::ActiveLanguageOf(store, instance) ==
													engine::script::Language::JavaScript;
				if (!tab.Shader) tab.Path = engine::script::ActiveSourceOf(store, instance);
				ReadOpenedSource(
					store,
					instance,
					tab.Shader,
					tab.JavaScript,
					tab.Path,
					tab.SourceBaseline,
					tab.SourceBaselineReadable
				);
				tab.Text = tab.SourceBaseline;
				opened = true;
			}
		});
		if (!opened) {
			return;
		}
		if (Commands != nullptr) tab.RecoveryId = Commands->Track(world, instance);
		tab.FactoryTabIdentity = AllocateFactoryTabIdentity();

		if (line > 0) tab.Edit.MoveCaretTo = LineOffset(tab.Text, line);
		const bool first = Scripts.empty();
		Scripts.push_back(std::move(tab));
		ActiveScript = static_cast<int>(Scripts.size() - 1);
		FocusScripts = 4;
		DockFirstScript = first ? 4 : 0;
		if (Prefs.SourceEditor.OpenOnOpen) OpenScriptExternally(Scripts.back(), std::max(line, 1));
	}

	bool Editor::SaveScriptTab(OpenScript &tab) {
		if (!RefreshExternalScript(tab, true) || tab.External.Conflict) {
			tab.SaveFailed = true;
			Say("resolve the external editor conflict before saving", LogLevel::Warning);
			return false;
		}
		if (!tab.World.IsValid()) {
			tab.SaveFailed = true;
			Say("could not save script buffer", LogLevel::Warning);
			return false;
		}

		bool saved = false;
		const bool separate = std::any_of(Scripts.begin(), Scripts.end(), [&](const OpenScript &other) {
			return &other != &tab && other.World == tab.World && other.Modified && !other.Shader &&
				   other.Path.IsValid() && other.Path == tab.Path;
		});
		Universe->Enter(tab.World, [&](Store &store) {
			std::string current;
			bool readable = false;
			if (!ReadOpenedSource(
					store, tab.Instance, tab.Shader, tab.JavaScript, tab.Path, current, readable
				) ||
				!readable || !tab.SourceBaselineReadable || current != tab.SourceBaseline)
				return;
			saved =
				tab.Shader
					? WriteSourceDocument(store, tab.Instance, SourceDocumentKind::Shader, tab.Path, tab.Text)
					: WriteProgramDocument(store, tab.Instance, tab.JavaScript, separate, tab.Path, tab.Text);
		});
		if (!saved) {
			tab.SaveFailed = true;
			Say("could not save script buffer; the source may have changed", LogLevel::Warning);
			return false;
		}

		tab.SourceBaseline = tab.Text;
		tab.SourceBaselineReadable = true;
		tab.Modified = false;
		tab.SaveFailed = false;
		MarkModified();
		return true;
	}

	void Editor::FollowScriptSources() {
		if (Universe == nullptr) return;
		for (OpenScript &tab : Scripts) {
			if (tab.Shader || !tab.World.IsValid()) continue;
			Universe->Enter(tab.World, [&](Store &store) {
				if (!store.Alive(tab.Instance)) return;
				const Name path = engine::script::ActiveSourceOf(store, tab.Instance);
				const auto *cache = store.Resource<engine::script::SourceCache>();
				const uint64_t identity = cache != nullptr ? cache->Identity() : 0;
				const uint64_t revision = cache != nullptr ? cache->Revision() : 0;
				const Name known = tab.ChangedOutside ? tab.OutsidePath : tab.Path;
				if (path == known && identity == tab.SeenCacheIdentity && revision == tab.SeenCacheRevision)
					return;
				tab.SeenCacheIdentity = identity;
				tab.SeenCacheRevision = revision;

				// A switch of language is a different document, not a new program.
				if (engine::script::LanguageOf(path.IsValid() ? path.Text() : std::string_view{}) !=
					(tab.JavaScript ? engine::script::Language::JavaScript : engine::script::Language::Luau))
					return;
				std::string text;
				bool readable = false;
				if (!ReadOpenedSource(store, tab.Instance, false, tab.JavaScript, path, text, readable) ||
					!readable)
					return;
				if (path == tab.Path && text == tab.SourceBaseline) {
					tab.ChangedOutside = false;
					return;
				}
				if (!tab.Modified) {
					tab.Path = path;
					tab.SourceBaseline = text;
					tab.SourceBaselineReadable = true;
					tab.Text = std::move(text);
					tab.ChangedOutside = false;
					return;
				}
				tab.ChangedOutside = true;
				tab.OutsidePath = path;
				tab.OutsideText = std::move(text);
			});
		}
	}

	std::filesystem::path Editor::ExternalStagingRoot() const {
		// Beside the editor's own folder rather than inside it, so the folder an
		// external editor opens holds scripts and nothing else.
		return Prefs.SourceEditor.StagingFolder.empty()
				   ? ConfigRoot().parent_path() / "workspace"
				   : std::filesystem::path(Prefs.SourceEditor.StagingFolder);
	}

	void Editor::OpenScriptExternally(OpenScript &tab, int line) {
		std::string error;
		if (!tab.External.Active()) {
			std::string documentName = "Source";
			engine::script::Language language = engine::script::LanguageOf(tab.Path.Text());
			Universe->Enter(tab.World, [&](Store &store) {
				if (!store.Alive(tab.Instance)) {
					return;
				}
				if (const Name name = store.InstanceNameOf(tab.Instance); name.IsValid()) {
					documentName = std::string(name.Text());
				}
				if (!tab.Shader) {
					language = engine::script::ActiveLanguageOf(store, tab.Instance);
				}
			});

			const Name worldName = Universe->NameOf(tab.World);
			const std::string_view extension = tab.Shader ? std::string_view("glsl")
											   : language == engine::script::Language::JavaScript
												   ? std::string_view("js")
												   : std::string_view("luau");
			const std::filesystem::path staged = ExternalDocumentPath(
				ExternalStagingRoot(),
				worldName.IsValid() ? worldName.Text() : std::string_view("World"),
				documentName,
				extension
			);
			if (!StageExternalDocument(staged, tab.Text, tab.External, error)) {
				Say("external editor: " + error, LogLevel::Warning);
				return;
			}
		}

		// Without a requested line the editor opens where the Studio caret is.
		int column = 1;
		if (line <= 0) {
			const int caret = std::clamp(tab.Edit.Caret, 0, static_cast<int>(tab.Text.size()));
			const std::string_view before(tab.Text.data(), static_cast<size_t>(caret));
			const size_t lineStart = before.rfind('\n');
			line = 1 + static_cast<int>(std::count(before.begin(), before.end(), '\n'));
			column = 1 + caret - (lineStart == std::string_view::npos ? 0 : static_cast<int>(lineStart) + 1);
		}
		if (!LaunchExternalEditor(
				Prefs.SourceEditor, tab.External.Path, error, line, column, ExternalStagingRoot()
			)) {
			Say("external editor: " + error, LogLevel::Warning);
			return;
		}
		Say("opened " + tab.External.Path.string());
	}

	bool Editor::RefreshExternalScript(OpenScript &tab, bool force) {
		if (!tab.External.Active()) {
			return true;
		}
		const double now = engine::core::Clock::Seconds();
		if (!force && now < tab.ExternalCheckAt) {
			return true;
		}
		tab.ExternalCheckAt = now + 0.25;

		const bool wasConflict = tab.External.Conflict;
		std::string reloaded;
		std::string error;
		switch (RefreshExternalDocument(tab.External, tab.Text, reloaded, error, force)) {
		case ExternalRefresh::Reloaded:
			tab.Text = std::move(reloaded);
			tab.Modified = !tab.SourceBaselineReadable || tab.Text != tab.SourceBaseline;
			if (tab.Modified && Prefs.SourceEditor.SaveOnChange && !force) SaveScriptTab(tab);
			break;
		case ExternalRefresh::Conflict:
			if (!wasConflict) {
				Say("external editor conflict in " + tab.External.Path.string(), LogLevel::Warning);
			}
			break;
		case ExternalRefresh::Failed:
			Say("external editor: " + error, LogLevel::Warning);
			if (!force) tab.ExternalCheckAt = now + 5.0;
			return false;
		case ExternalRefresh::Unchanged:
			// The other direction: text typed in Studio goes to the staged file,
			// so an editor that reloads unmodified files follows along.
			if (tab.Text != tab.External.Baseline && !KeepStudioDocument(tab.External, tab.Text, error)) {
				Say("external editor: " + error, LogLevel::Warning);
			}
			break;
		}
		return true;
	}

	void Editor::ClearScriptTabs() {
		for (OpenScript &tab : Scripts)
			ReleaseExternalDocument(tab.External);
		Scripts.clear();
		ActiveScript = -1;
		ScriptPopupOpen = false;
		ScriptPopupWorld = {};
		ScriptPopupInstance = {};
		ScriptPopupChoice = 0;
		ScriptPopupAnchor = -1;
		ScriptPopupCaret = -1;
		ScriptCompletions.clear();
		ScriptSignature.reset();
		ScriptHoverWord.clear();
		ScriptHoverText.clear();
		ScriptHoverAnchor = -1;
		ScriptHoverWorld = {};
		ScriptHoverInstance = {};
	}

	bool Editor::HistoryActionInProgress() const {
		return Commands != nullptr && Commands->BatchDepth != 0;
	}

	bool Editor::WorldLifecycleBlocked() const {
		return (Universe != nullptr && (Universe->IsEntering() || Universe->TickInFlight())) ||
			   HistoryActionInProgress() || DeleteActionDepth != 0 || PluginUseDepth != 0 ||
			   PluginWidgetDrawDepth != 0 || PluginReloadInProgress;
	}

	bool Editor::CanFinishRecording() const {
		return Commands != nullptr && !HistoryActionInProgress() && Commands->IsRecordingInProgress();
	}

	bool Editor::FinishRecording(std::string_view identifier, FinishOperation operation) {
		if (!CanFinishRecording()) return false;
		if (operation == FinishOperation::Cancel) TrackScriptTabs();
		const bool finished =
			Commands->FinishRecording(identifier, operation, [this] { RebindScriptTabs(); });
		return finished;
	}

	void Editor::TrackScriptTabs() {
		if (Commands == nullptr) return;
		for (const WorldId world : Universe->Worlds()) {
			Universe->Enter(world, [&](Store &store) {
				for (OpenScript &tab : Scripts) {
					if (tab.World == world && store.Alive(tab.Instance)) {
						tab.RecoveryId = Commands->Track(world, tab.Instance);
					}
				}
			});
		}
	}

	void Editor::RebindScriptTabs() {
		if (Commands == nullptr) return;
		for (OpenScript &tab : Scripts) {
			if (!tab.RecoveryId) continue;
			const auto [world, restored] = Commands->ResolveBinding(tab.RecoveryId);
			if (!world.IsValid() || restored == NULL_ENTITY) continue;
			tab.World = world;
			tab.Instance = restored;
		}
	}

	void Editor::CloseScriptTab(size_t index) {
		if (index >= Scripts.size()) {
			return;
		}
		if (ScriptPopupWorld == Scripts[index].World && ScriptPopupInstance == Scripts[index].Instance) {
			ScriptPopupOpen = false;
			ScriptCompletions.clear();
			ScriptSignature.reset();
			ScriptPopupWorld = {};
			ScriptPopupInstance = NULL_ENTITY;
			ScriptPopupChoice = 0;
			ScriptPopupAnchor = -1;
			ScriptPopupCaret = -1;
		}
		if (ScriptHoverWorld == Scripts[index].World && ScriptHoverInstance == Scripts[index].Instance) {
			ScriptHoverWord.clear();
			ScriptHoverText.clear();
			ScriptHoverAnchor = -1;
			ScriptHoverWorld = {};
			ScriptHoverInstance = {};
		}

		ReleaseExternalDocument(Scripts[index].External);
		Scripts.erase(Scripts.begin() + static_cast<long>(index));

		if (Scripts.empty()) {
			ActiveScript = -1;
		} else if (ActiveScript > static_cast<int>(index)) {
			--ActiveScript;
		} else if (ActiveScript >= static_cast<int>(Scripts.size())) {
			ActiveScript = static_cast<int>(Scripts.size()) - 1;
		}
	}

	// --- odds and ends -----------------------------------------------------------

	void Editor::Say(std::string text, LogLevel level) {
		// **Logged and nothing else.** The panel gets it back through the sink,
		// which is what keeps the editor's own lines and a script's `print` in
		// one list in the order they actually happened. Pushing here as well
		// would show every editor message twice.
		switch (level) {
		case LogLevel::Error:
			ENGINE_ERROR("{}", text);
			break;
		case LogLevel::Warning:
			ENGINE_WARN("{}", text);
			break;
		default:
			ENGINE_INFO("{}", text);
			break;
		}
	}

	void Editor::MarkModified() {
		Modified = true;
		DiffLoaded = false;
	}

	std::string Editor::TitleText() const {
		std::string title = GameName.IsValid() ? std::string(Label(GameName)) : std::string(DEFAULT_GAME);
		if (Modified) {
			title += " *";
		}
		if (AnyRunning()) {
			title += "  [";
			title += Runs.size() == 1 ? Describe(Runs.front().Mode) : "Running";
			title += "]";
		}
		return title;
	}
} // namespace studio
