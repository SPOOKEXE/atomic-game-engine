#pragma once

// Client-owned window, renderer, event loop and frame state.

#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/audio/Device.hpp>
#include <engine/control/DeviceBridge.hpp>
#include <engine/control/HookClient.hpp>
#include <engine/control/HookRegistry.hpp>
#include <engine/control/Server.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/FixedTimestep.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/delivery/IntakeBudget.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/Content.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/ShardFollow.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/gui/Input.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Rumble.hpp>
#include <engine/input/Translate.hpp>
#include <engine/net/Transport.hpp>
#include <engine/net/Wire.hpp>
#include <engine/parallel/FileLock.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/ScriptDataCaptureBridge.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/render/diagnostics/DebugPanels.hpp>
#include <engine/render/diagnostics/FrameStatistics.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/interface/SpatialInputQueue.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/portal/DoorwayPictures.hpp>
#include <engine/render/portal/PortalImageHost.hpp>
#include <engine/render/presentation/PresentationSchedule.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/render/presentation/WorldFrame.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Standby.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/script/DataCaptureDriver.hpp>
#include <engine/script/DataLifecycleBridge.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/PresentationStream.hpp>
#include <engine/world/Universe.hpp>

#include <client/Accessibility.hpp>
#include <client/Actions.hpp>
#include <client/ActiveScenes.hpp>
#include <client/CameraTemporalSamples.hpp>
#include <client/CellView.hpp>
#include <client/ClientLocale.hpp>
#include <client/Compositor.hpp>
#include <client/ContentDecoding.hpp>
#include <client/ContentLink.hpp>
#include <client/ControlsMenu.hpp>
#include <client/DataAudioObservation.hpp>
#include <client/DataFactoryRehydrator.hpp>
#include <client/DataFactoryRenderOnly.hpp>
#include <client/DebugPanel.hpp>
#include <client/EmulatedDevice.hpp>
#include <client/ImageGraphPacing.hpp>
#include <client/LiveImageGraphs.hpp>
#include <client/Options.hpp>
#include <client/ProceduralContent.hpp>
#include <client/Scene.hpp>
#include <client/Screenshot.hpp>
#include <client/ScriptInput.hpp>
#include <client/SettingsMenu.hpp>
#include <client/Sounds.hpp>
#include <client/Videos.hpp>
#include <client/WeatherSounds.hpp>
#include <cstdint>
#include <discord/Link.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <network/Presence.hpp>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct SDL_Window;
struct SDL_Gamepad;
struct SDL_Joystick;

namespace engine::inputactions {
	class ProfileKeeper;
}

namespace client {
	class PortalReadinessController;
	struct PortalReadinessEvidence;
	struct PortalReadiness;

	// The window, the renderer and the frame loop over one world.
	//
	// Initialise, then Run until it returns, then Shutdown. Non-copyable because
	// it owns an SDL window and a graphics device, and there is no sensible
	// meaning for a second object holding the same two.
	class Client {
	  public:
		Client();
		~Client();

		Client(const Client &) = delete;
		Client &operator=(const Client &) = delete;

		// Applies `options`, opens the window, starts the renderer and builds
		// the demo world.
		//
		// @param options Parsed command line. Copied, not referenced.
		// @return False if SDL, the window or the renderer would not start. The
		//         reason is logged before returning, because the caller has no
		//         way to say anything more useful about it than that.
		bool Initialise(const Options &options);

		// Tears the window and renderer down, in that order for a reason the
		// implementation explains, and stops the job system. Safe to call
		// whether or not Initialise got as far as opening anything.
		void Shutdown();

		// Runs until the window is closed, the frame budget is spent, or the
		// profile duration elapses. Returns the process exit code.
		int Run();

		// The connection to a server, when `--connect` was given.
		//
		// For a test, which is the only way to prove a join happened rather than
		// a socket being opened.
		//
		// @return The connector, or null when running the demo alone.
		engine::replication::Connector *Server() {
			return Connection.get();
		}

		// Ends the session with the server and releases everything it held.
		//
		// The replicated world, its script VM, its GPU content, the portal
		// replicas, the content relay, the socket and the connection all go.
		// The server hears a goodbye where the wire has one. Local worlds keep
		// running, so the client is left as if it never connected. Doing
		// nothing when not connected is fine.
		void Disconnect();

		// Dials a server from a disconnected client.
		//
		// Disconnects first when a session is open, so this is also how a
		// client moves to a different server with a hard cut. The portal
		// handoff is the seamless path; this is the one with nothing carried.
		//
		// The server dialled becomes the home server: where a client goes when a
		// server a teleport or portal led it to is lost for good.
		//
		// @param address `host:port` of the server.
		// @return False when the address does not parse or the socket or the
		//         replicated world could not be made. The client is then left
		//         disconnected.
		bool Connect(const std::string &address);

		// Runs one iteration of the main loop: input, network, simulation and
		// at most one presented frame. `Run` is this in a loop; a test drives it
		// directly to act between frames.
		void Step();

		// Empties the metric counters after a frame. A benchmark run keeps them,
		// because its report is what they grew by over the whole run.
		void ClearCounters();

		// How many worlds this client's universe holds, local and replicated.
		size_t WorldCount() const;

		// The renderer's logical GPU allocation counters, for a test or a panel.
		engine::render::GpuMemoryStatistics GpuMemory() const {
			return Renderer.MemoryStatistics();
		}

	  private:
		struct ContentSession;
		// Builds the demo worlds `--script`/`--worlds` describe.
		//
		// @return `false` when a world could not be created or its scene script
		//         failed. A client that presented a black screen instead would
		//         leave somebody wondering why.
		bool BuildDemoWorlds();
		// Loads the interface fonts the first time a world has text to shape, for
		// every world this client draws.
		void LoadInterfaceFontsFor(engine::ecs::Store &store);

		// Loads an `.agame` or `.aworld` from `--game` and starts its scripts in
		// both roles.
		//
		// @return `false` when the file would not load or holds no worlds.
		bool LoadGameFile();

		// Everything after the worlds exist: the profiler wait, and the flag
		// that says the frame loop may begin.
		//
		// **Split out when `--game` arrived**, because two ways of building the
		// worlds sharing one tail is one tail; two copies of it is where the
		// profiler wait ends up on one path and not the other.
		//
		// @return `true` when the client is ready to run.
		bool FinishStartup();
		// Activates client-owned MCP rows after every backing service exists.
		void ConfigureControlHooks();
		// Reconciles the factory-owned world after the control boundary has
		// committed it. This runs only on the driver thread that owns Universe.
		bool ReconcileDataFactoryWorlds();
		bool PublishDataFactoryWorld(engine::world::WorldId world);
		void RemoveDataFactoryWorld(engine::world::WorldId world);
		bool InitialisePresentationHost();
		bool PumpPresentationHost();
		void ResetPlayPresentation();
		void PumpPlayPresentation();
		bool ReceivePlayPresentation(std::span<const std::byte> message);
		void ClearPlayPresentationRoutes();

		void PumpEvents();

		// Plays as another device from here on: the window takes its size and
		// every world is told its input kinds. See `EmulatedDevice::Select`.
		bool EmulateDevice(std::string_view id, bool landscape, std::string &failure);
		void CaptureFrame(const engine::render::View &view, engine::world::WorldId inputWorld);
		float PresentationAlpha(engine::world::WorldId world) const;
		// Answers what has arrived on the control port, sleeping up to `patience` for it.
		void PumpControl(std::chrono::nanoseconds patience);

		// Removes a world's installed render pipeline and its bookkeeping row.
		//
		// @param world The world going away.
		void ForgetWorldPipeline(engine::world::WorldId world);
		void SubmitTeleportRequests(double nowSeconds);
		// Sends the replica's queued `ChatChannel:SendAsync` sends to the server.
		void SubmitTextChat(double nowSeconds);

		// Sends RemoteEvent requests scripts queued since the last frame.
		void SubmitRemoteEvents(double nowSeconds);
		// Shows the interface world in the player's locale, takes a change a script
		// made, and tells the server when either moved it.
		void SyncLocale(double nowSeconds);

		// Keeps the shown world's controls as this person has them, and runs the
		// controls page.
		//
		// @param navigates Whether this frame's keys are for the page.
		void SyncControls(engine::world::WorldId world, bool navigates);
		// Sends the replica's queued uses of its player's held tool to the server.
		void SubmitToolActivations(double nowSeconds);
		// Exit code for a run whose heap kept climbing, and for one that was
		// asked to check and could not.
		//
		// Distinct from 1 and 2, which a client already uses for a failed
		// startup and a bad command line: a soak recipe has to be able to tell
		// "this build leaks" from "this build would not start".
		static constexpr int EXIT_RUNAWAY_HEAP = 3;

		// The requested profiling artifacts could not be written. A profiling job
		// that reports success without its evidence is not a successful job.
		static constexpr int EXIT_PROFILE_ARTIFACT = 4;

		// Below this many seconds of readings a slope is noise. Six, because a
		// least-squares fit over five points is as answerable to one outlier as
		// to the trend.
		static constexpr double MINIMUM_GROWTH_WINDOW_SECONDS = 6.0;

		// Reports whether any tag outran `Options::HeapGrowthLimit`, naming each
		// one. Returns the process exit code.
		int CheckHeapGrowth();

		// Rebuilds the heap tree, history and growth report the F5 panel draws.
		//
		// Called when a reading is taken - once a second - rather than when the
		// panel repaints, which is twenty times a second.
		void RefreshHeapReport();

		void WriteSnapshot();

		// Shows `text` in the corner for this long.
		void ShowToast(std::string text, double seconds = SCREENSHOT_TOAST_SECONDS);

		// Adds this drawn frame's system times and counters to the F5 windows.
		void KeepFrameRows(std::span<const engine::core::Counter> counters);

		// Switches the update profiler by who reads it now: F5, the F9 tab, a report, a
		// benchmark that warms up, or `update_counts`. Nothing else in the client switches it.
		//
		// @param benchmarking Whether a benchmark counts updates now.
		void FollowUpdates(bool benchmarking);

		// Saves raw, q50, q90 and max over the last ten frames, for F1.
		void WriteProfilerReport();

		// Opens the socket, creates the replica world and joins.
		//
		// @return `false` when the address will not parse or the socket will not
		//         open. A client that meant to connect and silently did not is
		//         a client that looks like a server bug.
		bool BeginConnecting();

		// Finds a session to connect to, and fills in `ConnectAddress`.
		//
		// **The one blocking wait in this program**, and it is before the loop
		// rather than inside it - the same place as binding a socket. A beacon
		// announces once a second, so a search has to be able to sit still for
		// longer than that or it is a coin flip.
		//
		// **Punches on `Socket`, which is why the socket is opened first.** A
		// router's NAT mapping belongs to a port: a hole punched on some other
		// socket punches a hole to a socket the server will never send to. The
		// connector then drains that socket and routes rendezvous traffic back
		// through the presence - `replication::Connector::SetForeign`.
		//
		// @return `false` when nothing was found, or when what was given does
		//         not parse. A client that meant to find a session and silently
		//         ran single-player is one that looks like a broken server.
		bool FindSession();

		// Builds the delivery client and fetches the catalogue.
		//
		// **Reports what is reachable rather than loading anything**, because
		// there is nothing yet to load it into: mesh and texture importing are
		// `ROADMAP.md` v0.9's and land beside this. What this does earn today is
		// real - it proves the configured origins answer, that their manifest
		// verifies against the publisher key, and what is available by kind. A
		// content misconfiguration then shows up at start-up with a reason,
		// instead of as missing geometry much later.
		//
		// @return `false` only when sources were configured and are unusable.
		//         No configuration at all is not a failure.
		bool BeginContentDelivery();

		// Builds the delivery client out of everything currently known.
		//
		// **One place rather than two**, because the source list is assembled
		// twice - once at start-up from this client's own configuration, and again
		// when a server says where content is - and two assemblers would drift the
		// day one of them learned about a new kind of source.
		//
		// @return `false` when sources were configured and are unusable.
		bool BuildContentClient(ContentSession &content);

		// Builds a delivery client that reads only the assets shipped with the
		// program, for a session nobody has given a source or a publisher key yet.
		// `BuildContentClient` replaces it once there is one.
		void BuildPackagedClient(ContentSession &content);

		// The profile `--content-profile` asks for, `Base` for a word it does not know.
		engine::assets::DeliveryProfile ChosenContentProfile() const;

		// Puts a new delivery client into a session, which then asks for everything
		// again.
		void
		InstallContentClient(ContentSession &content, std::unique_ptr<engine::delivery::AssetClient> built);

		// Whether a server may still say where content is.
		//
		// **What makes a missing publisher key "not yet" rather than "never".**
		// A client that was given an address and nothing else is exactly who
		// redirect mode is for, and refusing to start would put it out of reach.
		bool ExpectsServerContent() const;

		// Takes what a server said about content.
		//
		// **This client's own configuration wins and is tried first.** RUNNING.md
		// decides precedence by where a value came from: a source in a config file
		// or on a command line was stated by the person running this program, and
		// one that arrived over a wire was stated by a server they connected to.
		// So the server's list is *appended* rather than substituted - the order is
		// the policy, `delivery/AGENTS.md`, and appending is how "mine first, then
		// whatever the host knows about" is expressed without a policy flag.
		//
		// The same rule one field along: a publisher key pinned here is kept, and
		// a server's is adopted only when none was pinned. A pinned client refuses
		// rather than downgrades.
		//
		// **Every endpoint is untrusted.** One on a host `ContentAllowedHosts`
		// does not admit is dropped, and one naming a host *name* rather than an
		// address is dropped with one warning - `net::Endpoint::Parse` refuses a
		// name on purpose, and a stream of failures at fetch time would say the
		// same thing far less usefully.
		//
		// @param directory What the server said.
		// @since v0.16
		void AdoptContentDirectory(ContentSession &content, const engine::game::ContentDirectory &directory);

		// How many times one server may move its content before this client stops
		// following. An honest one says it once, at admission.
		static constexpr size_t MAXIMUM_CONTENT_DIRECTORIES = 8;

		// Visits the content session shown and every one held for a portal.
		void EachContentSession(const std::function<void(ContentSession &)> &visit);

		// Lets the next thing that names an asset ask for it again.
		void ForgetRequest(engine::core::Name name);

		// Drops the delivered sounds nothing in any world names.
		void ReleaseUnnamedSounds();

		// Advances content delivery and registers whatever arrived.
		//
		// Called once a frame, before the simulation and outside every render
		// pass - the two constraints that decide where this can go at all.
		void PumpContent();
		void RefreshContentBindings();
		void PumpContent(ContentSession &content, std::span<const engine::world::WorldId> worlds);
		// Registers one decoded asset for the owners of a session, and tells its worlds.
		void RegisterDecoded(
			ContentSession &content, std::span<const engine::world::WorldId> worlds, DecodedContent &asset
		);
		// Gives a planet's map to a session's worlds, and drops those none of them names.
		void KeepPlanetMap(
			ContentSession &content,
			std::span<const engine::world::WorldId> worlds,
			engine::core::Name name,
			const std::shared_ptr<const engine::scene::PlanetMap> &map
		);
		void RefreshImageGraphs(ContentSession &, std::span<const engine::world::WorldId>);

		// Hands the session's worlds the mesh names its store published.
		//
		// **Names, not content**, and the only way a scene can discover what
		// there is to name - see `scene/PublishedCatalogue.hpp`. Naming one is
		// still what fetches it.
		void OfferPublishedContent(ContentSession &content, std::span<const engine::world::WorldId> worlds);

		// Requests each name once per session, scanning only worlds whose
		// content-bearing component revisions or counts changed.

		void RequestWantedContent(ContentSession &content, std::span<const engine::world::WorldId> worlds);

		// Collects one world's demand when content references change.
		//
		// @param world The world to scan. A world with no valid id is skipped.
		// @return Whether `content.Wanted` holds a new answer.
		bool ScanWantedContent(ContentSession &content, engine::world::WorldId world);

		// Puts back what streamed local worlds left in cell bundles. The world
		// shown is the world simulated here, so its scenery stays in it.
		bool OpenStreamedWorlds(std::span<const engine::world::WorldId> worlds);

		// Moves the streaming cells of the session's worlds one tick along. Worlds
		// that do not stream have none.
		void StreamCells(ContentSession &content, std::span<const engine::world::WorldId> worlds);

		// Adds what a streamed world's cells lease to `content.Wanted`, and lets go
		// of what nothing in it has named for its grace period.
		//
		// @param scanned Whether `content.Wanted` is this world's new demand.
		void HoldCellContent(ContentSession &content, engine::world::WorldId world, bool scanned);

		// Lets one world's copy of an asset go. Naming it again fetches it again.
		void ReleaseAsset(ContentSession &content, engine::core::Name name, engine::core::Name owner);

		// Records which image slots name image graphs, and asks for the packaged
		// assets a world names, before the catalogue is ready. Neither needs a
		// catalogue, so both should draw even when the content origin never answers.
		void
		RequestOriginFreeContent(ContentSession &content, std::span<const engine::world::WorldId> worlds);

		// Asks for one asset, once.
		//
		// @param texture The name. An invalid one, or one already asked for, is
		//        ignored.
		void RequestAsset(
			ContentSession &content,
			const engine::core::Name &texture,
			engine::core::Name requestingOwner = {}
		);

		// Brings the mixer into line with every simulated world's `Sound` rows.
		//
		// After the tick and before presentation, so what a script set this
		// frame is heard this frame. Runs whether or not a device opened: a
		// null device drains the queue like a real one, which is what keeps the
		// path exercised on a machine with no output rather than only on one
		// with speakers.
		void PumpSounds();

		// Moves the videos of every drawn world on by some time.
		//
		// After the tick and before `PumpSounds`, so a script's `Play` is seen
		// this frame and a factory run hears it in this tick's audio. Works
		// without a device, and then the videos are silent.
		//
		// @param seconds Time since the last call. Not called while the world is
		//        paused.
		// @since v0.27
		void AdvanceVideos(double seconds);

		// Hands a world's new pictures to the renderer.
		//
		// @param owner The world's residency namespace.
		// @return Whether any texture changed.
		// @since v0.27
		bool UploadVideos(engine::world::WorldId world, engine::core::Name owner);

		// Tells Discord what is being played, and keeps that connection alive.
		//
		// Beside `PumpSounds` and bounded the same way: cheap when nothing is
		// configured, and safe every frame because `discord::Link` sends only
		// what changed and only as often as the protocol allows.
		//
		// @param nowSeconds This process's monotonic clock.
		// @since v0.17
		void PumpDiscord(double nowSeconds);

		// Makes the link, if the flags asked for one.
		//
		// Called once, from `Run`. Nothing is allocated and no socket is opened
		// for a program nobody configured this for, which is every default
		// install.
		//
		// @since v0.17
		void StartDiscord();

		// What the Discord templates can name, filled from this frame.
		//
		// @return The tokens and what they resolve to.
		// @since v0.17
		discord::Facts DiscordFacts() const;

		// Opens the audio device and builds the mixer's routing.
		//
		// @return `false` only when a sound was asked for and cannot be played.
		//         **No device is not a failure**: a CI container and a machine
		//         with its output disabled both run quietly.
		bool BeginAudio();

		// Takes one tick's worth of what the server sent.
		//
		// @param nowSeconds The current time.
		void PollServer(double nowSeconds, bool presentationReady);
		void ReceiveServerMessage(std::span<const std::byte> message);

		// A connection held ready to the host of the shard behind a border.
		struct ShardBeside {
			engine::game::ShardFollowMessage Route;
			engine::net::Endpoint Endpoint;
			std::unique_ptr<engine::replication::Standby> Connection;
			// What came on it that is for the client once it plays there.
			std::vector<std::vector<std::byte>> Heard;
			bool Claimed = false;
		};
		// Follows the player from shard to shard of a split world.
		//
		// @return Whether the connection was changed or is about to be.
		bool PumpShards(double nowSeconds);
		bool OpenShard(const engine::game::ShardFollowMessage &route, double nowSeconds);
		void
		AdoptShard(ShardBeside &beside, const engine::game::ShardFollowMessage &answer, double nowSeconds);
		// Starts the picture again when the first of the new shard has come.
		void LandInShard(engine::ecs::Store &store);
		bool ReceivePortalSession(const engine::game::PortalSessionMessage &message);
		void PumpPortalSuccessor(double nowSeconds, bool presentationReady);
		struct PortalCopy;
		void PumpPortalCopies(double nowSeconds);
		// Pumps one copy. False when it is over and must be dropped.
		bool PumpPortalCopy(PortalCopy &copy, float distance, double nowSeconds);
		bool PortalSuccessorDrawable();
		void PumpPortalObservation(double nowSeconds);
		void DropPortalObservation();
		void RetainPortalObservation(engine::world::WorldId world);
		engine::world::WorldId AdmittedPortalCaptureWorld(double nowSeconds) const;
		// The world that answers an eye request into `destination`: the admitted
		// local replica of it when there is one, else its remote endpoint.
		engine::world::WorldId PortalEyeProducer(engine::core::Name destination, double nowSeconds);
		struct PortalWorldView;
		// Copies a presented world's content and camera-independent layers.
		bool CollectPortalWorld(PortalWorldView &packet, engine::world::WorldId world);
		// Draws what the doorways of `eyeWorld` lead to from the copies held here,
		// and gives `view`, that world's eye, their pictures.
		void DrawDoorways(
			engine::render::View &view, engine::world::WorldId eyeWorld, uint32_t width, uint32_t height
		);
		// @param presented Whether this display frame already presented `world`.
		bool PreparePortalWorldView(
			PortalWorldView &packet,
			engine::world::WorldId world,
			engine::render::View &view,
			uint32_t width,
			uint32_t height,
			bool presented = false
		);
		// Draws the frame from the copy of the world the eye is in, when it has
		// left `inputWorld` through a wormhole ahead of its body or behind it.
		//
		// @return Whether `view` was bound to that world.
		bool PrepareAwayEye(
			engine::render::View &view, engine::world::WorldId inputWorld, uint32_t width, uint32_t height
		);
		// Whether this display frame has already presented a world.
		bool PresentedThisFrame(engine::world::WorldId world) const;
		bool WaitingForPortalViews() const;
		bool PreparePortalEye(
			engine::render::View &view,
			engine::world::WorldId inputWorld,
			uint32_t width,
			uint32_t height,
			bool prepareNative = false,
			bool honorDisplayHold = true,
			bool primaryPresented = false
		);
		void DropPortalReplica(engine::world::WorldId world);
		// Drops the copies `over` picks, with their worlds.
		void DropPortalCopies(const std::function<bool(const PortalCopy &)> &over);
		// The nearest copy still being looked at, or null.
		const PortalCopy *NearestPortalCopy() const;

		// Copies this frame's keyboard and pointer onto a world's `InputState`.
		//
		// **One function because two worlds want it**, and they are not the same
		// kind of world: every simulated world takes it so that a script polling
		// `UserInputService` gets the same answer wherever it runs, and the
		// replicated world takes it because since v0.14 it holds this client's
		// camera and character.
		//
		// @param store The world to write into. Does nothing when it has no
		//        `InputState` resource.
		void WriteInput(engine::ecs::Store &store);

		// Runs the pads' motors as the effects of the played world ask.
		void DriveRumble();

		// Feeds what the world in front's scripts asked for through `AutomationService`
		// into `Input`, or cancels it.
		void DriveScriptInput();

		// Where emulated events land: the window, or the headless size.
		engine::input::AutomationSurface AutomationSurface() const;

		// Sends what the player is asking their character to do.
		//
		// **The intent and never the result**, which is the division
		// `Server::ApplyInputs` already states for shooting: a client says which
		// way it is walking and the host decides where that puts it. The
		// alternative - simulating the character here and submitting its
		// transform - puts a physics step on both ends and hands a client the
		// ability to state where its own body is.
		//
		// @param nowSeconds The current time.
		void SubmitMove(double nowSeconds);
		std::optional<uint64_t> InputTickAt(uint64_t localTick) const;

		// Steps what the local player owns (`physics::StepOwned`) with the move
		// just sent, and sends the server where that left it, stamped `tick`.
		void SubmitOwned(const engine::game::MoveInput &move, uint64_t tick, double nowSeconds);

		// Every `game::LIMB_POSE_TICKS` input ticks, tells the server where this
		// machine's animation has the local character's limbs, which is the pose
		// a fall there starts from.
		void SubmitLimbPose(uint64_t tick, double nowSeconds);

		// Gathers what the F4 panel shows. Rates are over the last second of
		// `LinkRecord`, because `net` keeps totals and no clock.
		//
		// @return The panel's view of the link, all zero and `Connected` false
		//         when this client was never given `--connect`.
		engine::render::NetworkStatistics SampleNetwork();

		// Logs what the replicated world received, drew and interpolated.
		//
		// Nothing when this client never connected. See the body for why it is
		// four numbers rather than one - "joined and drew nothing" and "never
		// joined" look identical from outside, and telling them apart is the
		// whole reason this exists.
		void ReportReplica();

		Options Settings;

		// The connection to Discord, or null when nothing is configured. See
		// `client/Settings.hpp` for where the `discord` flags come from.
		//
		// @since v0.17
		std::unique_ptr<discord::Link> DiscordLink;

		// When this process started, as a unix epoch second, for the elapsed
		// timer. Read once: `discord::Link` takes monotonic seconds and Discord
		// wants epoch ones, and this is the one place the two meet.
		//
		// @since v0.17
		int64_t DiscordStartedUnixSeconds = 0;

		SDL_Window *Window = nullptr;
		std::unique_ptr<AccessibilityAdapter> NativeAccessibility;
		engine::render::Renderer Renderer;

		// One compiler retains each world's accepted material and lens modules.
		engine::render::ShaderLibrary Shaders;

		// **What `Renderer::PostProcessShaderName` was last set to from this
		// world's own `scene::PostProcessShaderOf`.** `ShaderLibrary::
		// Changed` only fires when a *compiled module* moves, so a world
		// switching between two shaders it had already asked for once - both
		// already compiled - needs a second signal, and this is it: compared
		// every frame against what the world currently names, independent of
		// whether anything recompiled.
		engine::core::Name LastPostProcessShader;

		// **What an `EditableMesh` a script built converts into and
		// uploads**, one per client for `Shaders`' own reason: the ledger of
		// last-uploaded revisions is process-wide state, not world state.
		engine::render::EditableMeshUploader EditableMeshes;

		// The identical ledger, for `EditableImage`.
		engine::render::EditableImageUploader EditableImages;
		// Mesh attribute tiles lowered to data sources for live image graphs.
		engine::render::ImageGraphMeshUploader ImageGraphMeshes;

		engine::render::OverlayImage Overlay;

		// Screenshot state, for F2 and the `screenshot` control tool.
		// `ScreenshotRequested` asks the next submitted frame for an extra
		// 1920x1080 view of the shown camera; the token is that view's pending
		// capture.
		bool ScreenshotRequested = false;
		uint64_t ScreenshotToken = 0;
		// The line said in the corner after a file was saved, and the `Clock`
		// time it hides. Drawn on `Overlay`, so it is never in a capture.
		std::string ToastText;
		double ToastUntil = 0.0;
		bool ToastDrawn = false;

		// Keeps a click released after closing a raster debug panel from reaching the game input state.
		bool DebugPanelMouseCaptured = false;

		// The F9 interactive debug panel and its ImGui context.
		DebugPanel Debug;
		// Reused buffer the GPU FrameGraph tab drains into.
		engine::core::GpuFrameSample GpuSample;

		// Takes the readings of memory its graphs are due.
		void SampleMemoryGraphs();
		// Adds what the program holds and no heap tag tells.
		void AddCpuMemory(std::vector<engine::core::MemoryRow> &rows);
		// The profilers in a browser, started by `Options::DashboardPort`.
		engine::dashboard::Dashboard Web;
		// Hands it the worlds, the link and the card's figures when they are due.
		void SampleDashboard();
		// Gathers what the F9 panel shows this frame.
		DebugPanelSample SampleDebugPanel();

		// Changes the simulated network in front of every open socket and of
		// those opened later. Does nothing in a build without test hooks.
		void SimulateNetwork(const engine::net::NetworkProfile &profile);

		// Loses everything both ways, on every open socket, for this long.
		void InterruptNetwork(double seconds);

		// **What draws a `ScreenGui` in a shipped client.** `mono.client` does
		// not link `Engine::ui` and must not - that is what keeps Dear ImGui out
		// of a game binary - so the interface hook here is the engine's own
		// renderer over `gui::DrawList` rather than the editor's.
		//
		// One per client rather than one per world, because a client draws one
		// interface however many worlds it composites: a `ScreenGui` belongs to
		// the viewer, and `--worlds N` places four *views* rather than four
		// overlays.
		engine::render::InterfacePass Interface;
		bool BundledFontsAttempted = false;
		engine::render::ViewportFrames ViewportImages;
		engine::render::RenderCameras RenderCameras;

		// Whether the interface pass has been given its image resolver. Set
		// once; see the call site for why it is not done at start-up.
		bool InterfaceImagesReady = false;

		// Synthesises the `--click` press, once the interface has been laid out.
		//
		// **After a compile rather than at a frame number**, because a name can
		// only be resolved once something has resolved it: `gui::Resolved` is
		// written by the layout pass, so the earliest frame this can work on is
		// the first one that produced a draw list.
		//
		// @param store The drawn world, already laid out.
		void PressNamedElement(engine::ecs::Store &store);

		// How many frames the synthetic press has left to run.
		//
		// **Three states in one counter**: not started, pressed and waiting to
		// release, done. A press and a release on one frame is a click no
		// `gui::Router` can see - it holds the press across frames on purpose,
		// because that is what a press *is*.
		int ClickFrames = -1;

		// Whether `--type`'s string has been sent. Once per run, like the click.
		bool TypedTextSent = false;

		// How long this session has been drawing, in seconds.
		//
		// **What animation is played against**, and it is accumulated from the
		// frame delta rather than read from a wall clock: a run paused or ended
		// holds its animations where they were, and two runs of one recording
		// show the same frames.
		double AnimationSeconds = 0.0;

		// Device particle time owed since the last rendered image. Simulation may
		// run several updates between presentation deadlines, so handing the
		// renderer only the latest update's delta would slow particles by that
		// ratio.
		float ParticleDeltaSeconds = 0.0f;

		// Time owed to the next PreRender pass. This is separate from the device
		// delta because an unchanged prepared image can consume one without
		// submitting the other.
		float PresentationDeltaSeconds = 0.0f;

		// The compiled list the pass draws, kept across frames so its signature
		// can be compared. Holding one per frame would compute a signature, find
		// nothing to compare it against and rebuild every time - every cost of
		// the design and none of its benefit.
		engine::gui::Compiled InterfaceList;
		engine::world::WorldId InterfaceViewportWorld;
		bool InterfaceHasViewport = false;
		// Particles of the emitters in `InterfaceList`, as last given to `Interface`.
		engine::effects::InterfaceParticleFrame InterfaceParticles;

		// Where the pointer is, for the world's own interface. Long-lived: it
		// holds the hover and the press across frames.
		engine::gui::Router InterfaceRouter;
		engine::render::SpatialInputQueue InterfaceInput;
		uint32_t InterfaceDeliveryDepth = 0;
		bool InterfaceShutdownPending = false;
		uint64_t NextInterfaceSnapshot = 1;
		uint64_t InterfaceHostToken = 1;
		uint64_t DisplayedInterfaceSnapshot = 0;
		engine::render::SpatialSnapshotStatus DisplayedInterfaceStatus =
			engine::render::SpatialSnapshotStatus::NotRequested;
		engine::render::AdornmentPointerRouter AdornmentRouter;
		engine::render::AdornmentGeometry ClientAdornments;
		engine::render::FrameStatistics Statistics;

		client::Actions Actions;

		// The shipped client's own settings overlay. It is presentation state,
		// not a row in any simulated or replicated world.
		client::SettingsMenu Menu;
		client::ControlsMenu Controls;
		std::vector<engine::gui::SettingsMenuAction> MenuActions;
		// Null when this run keeps none.
		std::unique_ptr<engine::inputactions::ProfileKeeper> InputProfiles;
		bool SettingsMenuDrawn = false;
		// The interface world and value last written to `GuiService.MenuIsOpen`.
		engine::world::WorldId MenuOpenWorld;
		bool MenuOpenApplied = false;

		// This frame's raw input, before any world has been told about it.
		//
		// **Beside `Actions` rather than inside it**, because the two answer
		// different questions about one keyboard: `Actions` is "did the player ask
		// for the frame graph", and this is "is W held". `input/Translate.hpp`
		// carries the split.
		engine::input::Translator Input;

		// The input scripts make, and what the player is told about it.
		//@{
		engine::input::AutomationDriver Automation;
		engine::world::WorldId AutomatedWorld;
		ScriptInputNotice ScriptInput;
		// The line on the overlay now. A copy, since the notice rewrites its own.
		std::string ScriptInputDrawn;
		// Programs outside the engine that feed the played world's virtual devices.
		engine::control::DeviceBridge Devices;
		//@}
		engine::input::RumbleOutput Rumble;
		std::vector<SDL_Gamepad *> Gamepads;
		std::vector<SDL_Joystick *> Joysticks;

		// What the window was last told about the pointer.
		//
		// **The record of a system call, and deliberately not a copy of what a
		// script asked for.** `UserInputService.MouseBehavior` and
		// `MouseIconEnabled` are `scene::InputState` fields owned by a *world*,
		// and this client drives several - so a member holding "what a script
		// wants" is one fact per process for a fact there is one of per world,
		// and until v0.19 that is exactly what it was: `WriteInput` wrote it
		// once per world per frame and whichever world was entered last won.
		// Root `AGENTS.md` rule 2. What a script wants is read at the point of
		// use from `InterfaceWorld()`, which is the one world that owns the
		// pointer this frame.
		//
		// **These two stay, because nothing else knows them.**
		// `SDL_SetWindowRelativeMouseMode` and `SDL_ShowCursor` are
		// window-manager round trips on some platforms, so they are made on the
		// frame the answer changes and no other, and the previous answer is not
		// in any store.
		// arch-waiver ecs-copy: the record of a system call, not a copy of a world's
		// state. What a script asked for is read from `InterfaceWorld()` at the
		// point of use; nothing but SDL knows what the window was last told, and
		// SDL has no getter for it.
		engine::scene::MouseBehavior AppliedPointerMode = engine::scene::MouseBehavior::Default;
		bool AppliedPointerIcon = true;

		// Whether the window has been told somebody is typing.
		//
		// **The pointer pair's arrangement with one field instead of two**,
		// because what a text box wants is what the window was last told and
		// there is no second question to ask: `gui::FocusedTextBox` is the
		// authority and this is only the record of the last call made about it.
		// `SDL_StartTextInput` is a round trip for the same reason
		// `SDL_SetWindowRelativeMouseMode` is - it raises an on-screen keyboard
		// on a phone and starts an input method's composition on a desktop - so
		// it is made on the frame the answer changes and no other.
		bool TextInputActive = false;
		engine::core::FrameClock Clock;

		// The world, and the only place simulation state lives. Everything
		// below this line is the *program* - window, frame budget, panel
		// scroll - which is not world state and does not belong in the store.
		// The universe this client drives, and the world it draws.
		//
		// A client renders one world while the rest keep simulating, which is
		// why presentation is a separate call from the tick. Today there is one
		// world; nothing above this line assumes so.
		//
		// Held by pointer because a universe binds its driver thread on
		// construction, and that thread is decided in Initialise rather than
		// wherever this object was declared.
		std::unique_ptr<engine::world::Universe> Universe_;
		std::unique_ptr<engine::world::DataFactorySession> DataFactory;
		uint64_t DataFactoryStoreIdentity = 0;
		engine::world::WorldId DataFactoryWorld;
		std::unique_ptr<DataFactoryRehydrator> FactoryRehydrator;
		std::shared_ptr<DataAudioObservationHost> DataAudio;
		uint64_t DataAudioEpoch = 0;
		data_factory_render_only::Queue DataFactoryRenderOnly;
		std::shared_ptr<engine::script::QueuedDataLifecycleBridge> DataLifecycle;
		std::shared_ptr<engine::render::ScriptDataCaptureBridge> DataCapture;
		std::unique_ptr<engine::render::PortalImageHost> PortalImages;
		std::unique_ptr<engine::world::HostLink> PresentationLink;
		bool PresentationHostReady = false;
		std::unique_ptr<engine::world::PresentationStream> PlayPresentation;
		uint64_t PlayDirectorySession = 0, PlayDirectoryRevision = 0;
		uint64_t PlayRoutesRevision = 0;

		// The loopback MCP surface. It registers nothing and opens no socket when
		// `Options::ControlPort` is negative.
		engine::control::Server ControlServer;
		engine::control::HookClient ControlHookClient;
		engine::control::Surface ControlSurface{
			"atomic-client",
			"A shipped atomic game client. Its universe contains local scenes and may also contain a "
			"replica received from a dedicated server. Replica writes are refused by their store."
		};
		// Permanent product rows have named leases so shutdown removes them before borrowed services.
		std::vector<engine::control::HookLease> PermanentControlHooks;
		// A tap releases on the next input frame so scripts and GUI see its down edge.
		std::vector<engine::control::InputAutomationEvent> PendingControlInput;
		std::vector<engine::control::InputAutomationEvent> DeferredControlRelease;
		// Where the last injected motion put the pointer. The next one takes its
		// relative motion from here, as a device reports it.
		std::optional<engine::core::Vector2> ControlPointer;
		// Emulated fingers, delivered as SDL finger events; a tap's lift waits
		// for the next input frame for the same reason a click's release does.
		std::vector<engine::control::TouchAutomationEvent> PendingControlTouch;
		std::vector<engine::control::TouchAutomationEvent> DeferredControlLift;
		// The device `--device` or the `device_emulation` tool plays as.
		EmulatedDevice Device;
		std::optional<engine::control::HookLease> InputControlHook;
		std::optional<engine::control::HookLease> VisibilityObservationHook;
		std::optional<engine::control::HookLease> PhysicsObservationHook;
		std::optional<engine::control::HookLease> TemporalSampleHook;
		std::optional<engine::control::HookLease> RigExportHook;
		std::optional<engine::control::HookLease> DataAudioObservationHook;
		std::optional<engine::control::HookLease> DataFactoryLifecycleHook;
		std::optional<engine::control::HookLease> RenderGraphHook;
		std::optional<engine::control::HookLease> DataSceneHook;
		std::optional<engine::control::HookLease> SceneRenderingHook;
		std::optional<engine::control::HookLease> DataScriptPackageHook;
		std::optional<engine::control::HookLease> DataCaptureHook;

		// One VM per world, while a game file is being played. Held here as
		// well as by each world's scheduler, for the reason
		// `game::StartWorldScripts` gives: the scheduler's copy is a capture
		// inside a lambda and nothing else names it.
		//
		// **Keyed by world rather than parallel to `Simulated`**, because the
		// drawn world's VM is what `DeliverGuiEvents` needs and the two vectors
		// only line up on the path that fills both. `BuildDemoWorlds` fills one
		// of them, so an index into the other would have been right until
		// somebody ran the client without `--game`.
		DataFactoryRuntimeList Runtimes;
		// A replica world whose runtime may still need the server's script
		// language, with the limits it was built with; see
		// `AdoptReplicaScriptLanguage`. Dropped once client scripts arrive.
		struct PendingReplicaLanguage {
			engine::world::WorldId World;
			engine::script::RuntimeLimits Limits;
		};
		std::vector<PendingReplicaLanguage> PendingReplicaLanguages;
		// Switches each pending replica's runtime once its scripts arrive.
		void AdoptReplicaLanguages();
		engine::script::HostCallback DataCaptureDriverCallback;
		std::optional<uint64_t> DataCaptureDriverTicket;
		bool DataCaptureDriverCancelling = false;
		bool DataCaptureDriverCancelSent = false;
		std::string DataCaptureDriverSnapshot;
		engine::world::WorldId DataCaptureDriverWorld;
		engine::script::Runtime *DataCaptureDriverRuntime = nullptr;

		// The VM for one world, or null when it runs no scripts.
		//
		// @param world Which world.
		// @return The runtime, or null.
		engine::script::Runtime *RuntimeOf(engine::world::WorldId world);

		// Which world holds the input focus: the 2D tree that is laid out,
		// routed and typed into, and the one whose pointer settings the window
		// obeys.
		//
		// **The one the local player is standing in, which is not always the one
		// in front.** A connected client draws its local scene beside the
		// server's, and a person's `PlayerGui` is a subtree of their own
		// `Player` - a row in the replica. Compiling `Rendered` and delivering
		// the press there is what made every button in a replicated world
		// silent: the router picked the right element and the event went to the
		// wrong VM.
		//
		// **There is exactly one answer per frame and that is the point.**
		// `UserInputService.MouseBehavior` and `MouseIconEnabled` are per-world
		// facts with one window between them; every simulated world is told
		// what the pointer *did*, and only this one gets to say what it should
		// do. Anything else is a client whose cursor depends on which world was
		// entered last.
		//
		// @return The replicated world once the join has completed, and the
		//         drawn world otherwise.
		engine::world::WorldId InterfaceWorld() const;

		// The world the panels report on, and the first view composited.
		engine::world::WorldId Rendered;
		// The world the last displayed frame drew. At adoption it decides whether
		// the source route was on screen and so worth holding for one more frame.
		engine::core::Name DisplayedWorld;

		// The one rendering profile library loaded with this universe.
		// arch-waiver ecs-copy: the authored library, which is a property of the
		// universe rather than of any world in it. A world holds the *name* it
		// selected, so one graph edit reaches every world using that profile - the
		// copy the store would hold is the one this exists to avoid.
		engine::graph::PipelineSet RenderingProfiles;

		// Runtime keys are cached per world so one camera batch can retain each
		// world's selected graph without compiling it again every frame.
		struct InstalledWorldPipeline {
			engine::world::WorldId World;
			engine::render::WorldFrame Selection;
			engine::core::Name Runtime;
		};
		std::vector<InstalledWorldPipeline> InstalledWorldPipelines;

		// What to put in `render::View::Pipeline`, from that install.
		//
		// Invalid means the world named no `main` pipeline, which is the
		// ordinary case and draws the renderer's standard frame.
		engine::core::Name PipelineSelected;

		// The names of the worlds `--demo` has to make, for a demo of several. Else empty.
		std::vector<std::string> DemoWorlds;

		// Every world this client simulates, in creation order.
		std::vector<engine::world::WorldId> Simulated;

		// The completed product packets for every active world. Its views are
		// copied on the presentation lanes and submitted together below.
		ActiveSceneCollector ActiveScenes;

		// Opens one ephemeral UDP socket for this client, behind the conditions of
		// Settings.Network. `salt` gives each socket its own draws under one
		// seed. Null when the socket cannot be opened.
		std::unique_ptr<engine::net::Transport> OpenSocket(uint32_t salt);

		// The sockets of the server this client plays on, the one it is moving
		// to, the one it left and those it only looks into. For changing the
		// network in front of all of them at once.
		void EachSocket(const std::function<void(engine::net::Transport *)> &visit);

		// Keeps one sample of the connection when it is time for another.
		void RecordLink(const engine::ecs::Store &store, double nowSeconds);

		// Due capture frames advanced so far, indexing CaptureFrameSchedule.
		size_t CaptureScheduleIndex = 0;

		// Settings.FrameTimings output and the state its rows are measured from.
		std::ofstream FrameTimingFile;
		// `<FrameTimings>.passes.csv`: one row per pass of each timed frame.
		std::ofstream FramePassTimingFile;
		std::optional<engine::render::PresentationSchedule::TimePoint> LastTimedFrame;
		uint64_t CoreWaitTimed = 0;
		// Holds the device time of each pass while Settings.FrameTimings is set.
		std::optional<engine::render::RenderPassTimes> FramePassTimes;
		void RecordFrameTiming(engine::render::PresentationSchedule::TimePoint stepStarted);

		// The socket and the connection to a server. Both null unless
		// `--connect` was given, which is what keeps a single-player run from
		// opening a port it has no use for.
		std::unique_ptr<engine::net::Transport> Socket;
		// The connector borrows this move-only secret for the session lifetime.
		std::optional<engine::assets::SigningKey> ClientIdentity;
		// Keeps a second client of this person off the same key.
		std::optional<engine::parallel::FileLock> ClientSeat;
		std::unique_ptr<engine::replication::Connector> Connection;
		engine::net::Endpoint ConnectedServer;
		engine::game::ShardFollower Shards;
		std::vector<ShardBeside> ShardsBeside;
		bool ShardLanding = false;
		struct PortalWorldView {
			engine::render::WorldViewFrame Frame;
			engine::render::WorldCameraFrame Camera;
			engine::render::InterfacePass Interface;
			std::vector<engine::render::SurfaceView> Surfaces;
			engine::core::Name Pipeline;
			uint32_t SurfaceBounces = 0;
			uint32_t SurfaceLimit = 0;
			bool InterfaceReady = false;
		};
		struct PortalSuccessor {
			PortalWorldView View;
			engine::game::PortalSessionMessage Offer;
			std::optional<engine::game::PortalSessionMessage> Following;
			engine::net::Endpoint Endpoint;
			engine::world::WorldId World;
			std::unique_ptr<engine::net::Transport> Socket;
			std::unique_ptr<engine::replication::Connector> Connection;
			std::optional<engine::scene::CameraContinuation> Camera;
			std::unique_ptr<ContentSession> Content;
			std::optional<engine::script::PortalTransferMotion> Motion;
			// Source-world provenance for the copied camera, never sent to the successor.
			engine::ecs::Entity SourceCamera;
			engine::ecs::Entity SourceSubject;
			std::unique_ptr<engine::world::PresentationStream> Presentation;
			std::optional<engine::world::PresentationDirectory> PresentationRoutes;
			bool PresentationAnnounced = false;
			engine::ecs::Entity Player;
			double Deadline = 0;
			double AdmissionRetryAt = 0;
			double CancellationRetryAt = 0;
			double ReconnectAt = 0;
			bool DrawingArrivedPlayer = false;
			// Resolved primary eye destination that must reach the gate before adoption.
			engine::core::Name ArrivedEyeWorld;
			const char *PromotionBlocker = nullptr;
			bool ProceedSent = false;
			const char *ProceedBlocker = nullptr;
			uint64_t ProceedEyeImage = 0;
			size_t ProceedEyeSubmitted = 0;
			std::string ProceedEyeSource;
			bool ProceedEyeSourceRemote = false;
			uint64_t ProceedEyeCapture = 0;
			size_t ProceedProducerRequests = 0;
			size_t ProceedProducerRendered = 0;
			size_t ProceedProducerRefused = 0;
			bool Crossed = false;
			bool ResumeSent = false;
			bool Ready = false;
			bool CommitSent = false;
			bool Committed = false;
			// The retained image stays selected until this staged replica has every
			// receipt, asset, pose and capacity fact needed for live presentation.
			std::shared_ptr<PortalReadinessController> Readiness;
			std::optional<uint64_t> EmptyContentDemandRevision;
			uint64_t EmptyContentResourceRevision = 0;
			size_t UndeliverableAssetNames = 0;
			// Capture-only snapshot of the facts that kept a crossed successor image-only.
			std::shared_ptr<PortalReadinessEvidence> CapturedReadiness;
			std::shared_ptr<PortalReadiness> CapturedReadinessDecision;
			// Captured IDs and slot state used to explain which portal eye was probed.
			struct EyeProbe {
				// World chosen by the successor route.
				std::string SelectedWorld;
				// World resolved for the eye being captured.
				std::string EyeWorld;
				// Key used to address the eye's retained image.
				std::string ImageKey;
				// World currently associated with that image slot.
				std::string BoundWorld;
				// Whether the slot was prepared for capture.
				bool Prepared = false;
				// Retained portal image slot.
				size_t Slot = 0;
				// Image selected when the probe was captured.
				uint64_t Image = 0;
				// Image currently published by the slot.
				uint64_t CurrentImage = 0;
				// Image observed when capture was requested.
				uint64_t CaptureImage = 0;
				// World tick associated with the capture.
				uint64_t CaptureTick = 0;
				// Number of producer submissions observed by the probe.
				size_t Submitted = 0;
				// Whether the image producer passed its validity checks.
				bool ProducerValid = false;
				// Retained images for the two viewport destinations.
				std::array<uint64_t, 2> ViewportImages{};
				// Destination worlds associated with the viewport images.
				std::array<std::string, 2> ViewportDestinations{};
			};
			std::optional<EyeProbe> CapturedEyeProbe;
			std::optional<engine::script::PortalTransferFence> SourceFence;
			std::optional<engine::script::PortalTransferFence> DestinationFence;
			float ReadinessDistance = 0;
			bool HasReadinessDistance = false;
			bool SuppressRetainedCapture = false;
			bool LivePresentationReady = false;
			bool Refused = false;
			std::string Failure;
		};
		struct PortalCopy {
			engine::game::PortalSessionMessage Route;
			engine::net::Endpoint Endpoint;
			engine::world::WorldId World;
			std::unique_ptr<engine::net::Transport> Socket;
			std::unique_ptr<engine::replication::Connector> Connection;
			std::unique_ptr<ContentSession> Content;
			double Deadline = 0;
			float LastDistance = 0;
			bool HasDistance = false;
			bool Active = false;
			// Whether the server has heard from this connection, which it would
			// otherwise hold the join for.
			bool Greeted = false;
			// How far around its wormholes the copy goes, or zero for all of it.
			float Reach = 0.0f;
		};
		// Worlds behind the wormholes near the player, held before anybody goes
		// through: one a destination, for the doors to show and a crossing to adopt.
		std::vector<std::unique_ptr<PortalCopy>> PortalCopies;
		struct PortalObservation {
			PortalWorldView View;
			engine::world::WorldId World;
			engine::core::Name Authored;
			bool HoldDisplayEye = false;
			std::unique_ptr<engine::net::Transport> Socket;
			std::unique_ptr<engine::replication::Connector> Connection;
			std::unique_ptr<ContentSession> Content;
		};
		// One former body world, retained while the eye world still has a mouth into it.
		std::unique_ptr<PortalObservation> PortalPrevious;
		// Pictures of the worlds behind flat doorways, and the packets they are
		// drawn from, by world index.
		engine::render::DoorwayPictures DoorwayImages;
		std::unordered_map<uint32_t, std::unique_ptr<PortalWorldView>> DoorwayPackets;
		// The displayed world's rows while a body in them is part way through a doorway.
		std::vector<engine::scene::DrawInstance> GuestRows;
		// The packet of an eye away in a world no other packet draws, and that world.
		std::unique_ptr<PortalWorldView> AwayEye;
		engine::world::WorldId AwayEyeWorld;
		// Copies this display frame has already presented.
		std::vector<engine::world::WorldId> PortalPresented;
		// Borrows the selected packet for this draw; cleared when its session retires.
		PortalWorldView *PortalDrawing = nullptr;

		std::unique_ptr<PortalSuccessor> PortalNext;
		uint64_t NextPortalReplica = 1;
		engine::core::Name PortalEyeDestinations[2];
		// Authored worlds a capture has seen as ready local copies.
		std::unordered_set<std::string> CapturedReadyDestinations;
		// Initial entry waits once; body-world adoption preserves this viewport lifetime.
		bool InitialPortalViewsReady = false;

		// How this client finds a session, when it was not told an address.
		// Null unless `--browse` or `--rendezvous` was given.
		//
		// **Kept for the life of the run rather than dropped after the search.**
		// A rendezvous registration has to keep repeating or the router's
		// mapping expires underneath the session it opened, and the punch that
		// established the address is on the same socket the connector uses.
		std::unique_ptr<network::Presence> Discovery;

		// This tick's time, for the foreign-datagram handler - see
		// `server::Server::DiscoveryNow`, which has the same problem for the
		// same reason.
		double DiscoveryNow = 0.0;

		// What the advert this client is about to dial said the server accepts.
		//
		// **A hint that saves one round trip and decides nothing.** The server
		// chooses the transport; this only lets a client that already heard the
		// answer open on the right stack instead of being refused first. Empty
		// for an address somebody typed, which is the case the fallback exists
		// for.
		std::optional<engine::net::WireMode> Advertised;

		// One admitted content route and its demand state move together at handoff.
		// Relay outlives the delivery client that borrows it.
		struct ContentSession {
			std::unique_ptr<ContentLink> Relay;
			std::unique_ptr<engine::delivery::AssetClient> Client;
			// Whether `Client` has no source and reads only shipped assets. What waits
			// for a source then goes on waiting.
			bool PackagedOnly = false;
			std::unique_ptr<ProceduralContent> Procedural = std::make_unique<ProceduralContent>();
			std::string RelayName;
			std::vector<engine::delivery::Source> OfferedSources;
			// How many different directories the server has named this session.
			size_t Directories = 0;
			std::string PublisherKey;
			std::vector<std::byte> Grant;
			std::vector<engine::delivery::RequestId> Pending;
			std::vector<engine::delivery::RequestId> Issued;
			std::unordered_set<uint64_t> Asked;
			engine::imagegraph::Content GraphContent;
			// Reader caches, rebuilt from content-bearing ECS columns when they change.
			std::unordered_map<uint32_t, std::vector<engine::core::Name>> GraphReferences;
			// The graphs those references and the instances of the worlds keep running.
			LiveImageGraphs Graphs;
			std::unordered_map<uint32_t, uint64_t> ScannedAtRevision;
			// Revision each world's image graph references and packaged assets were
			// collected at while the catalogue was not ready yet. Kept apart from ScannedAtRevision so
			// the full demand scan still runs once the catalogue is ready.
			std::unordered_map<uint32_t, uint64_t> GraphScannedAtRevision;
			ImageGraphPacing GraphPacing;
			std::vector<engine::core::Name> Wanted;
			std::vector<engine::core::Name> Owners;
			// Maps of planets that `Client` cannot bring.
			std::vector<engine::core::Name> NoMaps;
			// The streaming cells of each world that has them, by world index.
			std::unordered_map<uint32_t, std::unique_ptr<CellView>> Cells;
			bool Requested = false;
			bool Reported = false;
			// The collision shapes of the meshes that arrived, while they are baked.
			engine::game::ArrivingCollision Collision;
			// What the delivery client handed over, while it is decoded.
			ContentDecoder Decoding;
		};
		std::unique_ptr<ContentSession> ContentState = std::make_unique<ContentSession>();
		// One intake allowance across active and observed worlds.
		engine::delivery::IntakeBudget ContentBudget;
		// And one for the decoded content that a frame registers.
		engine::delivery::IntakeBudget RegisterBudget{ContentDecoder::FRAME_BYTES};
		std::vector<engine::world::WorldId> ContentWorlds;
		std::vector<engine::render::WorldContentOwner> ContentBindings;

		size_t ContentMeshes = 0;
		size_t ContentTextures = 0;
		size_t ContentMaterials = 0;
		size_t ContentAnimations = 0;
		size_t ContentSounds = 0;
		size_t ContentVideos = 0;

		// The decoded audio this client has, by the name the manifest published
		// it under. **Converted to the device's format once, here** - the graph
		// must never resample on the callback thread, and a buffer converted
		// per voice would do it once per part playing a footstep.
		SoundCatalogue Audible;

		// The voices standing in for each world's `Sound` rows, one stage per
		// world. Node ids are minted per mixer and an entity is only unique
		// inside its own store, so a single stage across two worlds would
		// collide on both counts.
		std::unordered_map<uint32_t, SoundStage> Stages;
		// Thunder bindings remain listener-local and independent of authored sounds.
		std::unordered_map<uint32_t, WeatherSoundStage> WeatherStages;

		VideoLibrary Videos;

		// One per world, for the reason `Stages` gives. After the library, whose
		// worker they hold.
		std::unordered_map<uint32_t, VideoStage> VideoStages;

		// The busiest frame's counters, for the run's closing line. See where
		// they are folded for why the *last* frame's would be zero.
		uint64_t PeakTriangles = 0;
		uint32_t PeakDrawCalls = 0;

		// Instance-stream chunks offered and rewritten, summed over the run.
		//
		// **The resident-row result, not the old upload-order estimate.** Draw order
		// and visibility are uint indices now, so only a new or changed entity row
		// contributes to the dirty side of this ratio.
		//
		// Summed rather than peaked, unlike the two above: the question is what a
		// typical frame costs, and a peak would report the one frame a world
		// streamed in on.
		//
		// @since v0.19
		//@{
		uint64_t TotalInstanceChunks = 0;
		uint64_t DirtyInstanceChunks = 0;
		uint64_t TotalInstanceRows = 0;
		uint64_t DirtyInstanceRows = 0;
		//@}

		// Presentation is a consumer of updated state, not the clock that drives
		// it. This deadline is observed after the update and never sleeps it.
		engine::render::PresentationSchedule Presentations;

		// Scene, game UI, and viewport geometry are retained independently. A
		// scene-only update does not rebuild the interface image, and a restored
		// window can present the retained composition without rebuilding either.
		engine::render::PresentationDamageTracker PresentationDamage;
		// See `ScenePresentationState::LastBesideRows`.
		uint64_t SignedBesideRows = 0;
		engine::render::ParticleLayerVisibility ParticleVisibility;
		uint32_t PresentedImages = 0;

		// Content and shader uploads can change pixels without changing a draw row.
		// Set by those upload doors and cleared only after a rendered image.
		bool VisualResourcesChanged = true;

		// The window system can invalidate a presented image without changing any
		// scene input, for example after restore or expose.
		bool PresentationInvalidated = true;

		// The scheduler's observable result. These are session counters rather
		// than per-frame metrics because most update iterations intentionally end
		// without a frame whose metric buffer could carry them.
		uint64_t UpdateIterations = 0;
		uint64_t PresentationOpportunities = 0;
		uint64_t UnchangedPresentationsSkipped = 0;

		CameraTemporalSamples CameraSamples;

		// The audio device, when one opened. Null runs silently.
		std::unique_ptr<engine::audio::Device> Sound;

		// The world the server owns. Invalid when not connected.
		engine::world::WorldId Replicated;

		// Whether the join has been reported, and therefore whether the
		// replicated world has a view channel yet. A client logs "joined" once,
		// not every frame at six hundred a second.
		bool ReportedJoin = false;

		// The operating system's locale, the interface world's, and the one this
		// server was last told, which is empty until it has been.
		std::string SystemLocale;
		LocaleFollower Locales;
		std::string SentLocale;

		// The automatic redial after a lost session. `ReconnectAt` is zero when
		// none is pending; `ReconnectsLeft` refills on every successful join.
		double ReconnectAt = 0.0;
		int ReconnectsLeft = 0;

		// The server the person asked for, as opposed to one a teleport or a
		// portal led to. Set by the first dial after a deliberate `Connect`,
		// `Disconnect` or start, and kept through every move after it.
		struct HomeServer {
			engine::net::Endpoint Server;
			// The key the person pinned it with, or empty.
			std::string ServerKey;
		};
		std::optional<HomeServer> Home;

		// `Connect` and `Disconnect` without touching `Home`: what a teleport, a
		// redial and a lost session use.
		bool Dial(const std::string &address);
		void ReleaseSession();

		// Plans a fresh join of the home server, with a full set of retries, when
		// the server given up on is a different one. At home there is nowhere
		// left to go, so this happens once. `ReconnectAttempts` of zero asked
		// for no automatic dialling, this included.
		void GoHome(double nowSeconds);

		// After a session was lost or could not be dialled: the same server again
		// while attempts are left, then home.
		void PlanRedial(double nowSeconds);

		// A handoff the server sent during a poll, acted on after it: the
		// connection that delivered it cannot be torn down inside its own poll.
		std::optional<engine::game::TeleportHandoff> PendingHandoff;
		// Which server to dial for a teleport, and the way back from one.
		engine::game::TeleportFollow Teleport;
		// Set from a teleport's dial until a server gives this client a player.
		// A server that refuses one then is left, not watched.
		bool PlayerOwed = false;
		// Set by that refusal, and acted on after the poll that delivered it.
		bool AdmissionRefused = false;
		// The loading gui and settings between two servers' worlds.
		engine::game::TeleportLuggage Luggage;

		// Starts following a handoff and dials what the follow asks for.
		//
		// @return Whether it dialled, which replaced the connection.
		bool PumpTeleportFollow(double nowSeconds);

		// Whether the key exchange's outcome has been reported.
		//
		// Separate from the join because the two now fail differently: an
		// exchange that never completes and a world that never finishes
		// arriving both look like "nothing happened" from outside, and they want
		// completely different investigations.
		bool ReportedAdmission = false;
		bool FreshAdmissionSent = false;

		// One input timeline survives replica replacement. The epochs map the
		// current replica's clock without changing that world's simulation time.
		uint64_t SubmittedMoveTick = 0;
		uint64_t SubmittedPoseTick = 0;
		std::array<float, 3> CapturedSubmittedMoveDirection{};
		uint64_t InputLocalEpoch = 0;
		uint64_t InputSequenceEpoch = 0;

		// Whether F4 has already said there is no network to show. Once, not
		// once per press.
		bool ReportedNoNetwork = false;

		// The last minute of `Connection`, sampled while it is polled.
		engine::replication::LinkHistory LinkRecord;

		// The camera the rendered world placed this frame.
		//
		// Held on the client rather than read twice because the replicated
		// world is drawn through it and has no camera of its own: a camera is
		// an entity, and a replica may not mint one until the predicted-entity
		// index range exists.
		// The surface camera this frame renders an offscreen view from, and
		// whether the world had one. See `FindSurfaceCamera`.
		// **Every surface camera the drawn world holds, rebuilt each frame.**
		// A vector rather than one view and a flag: the pipeline renders a
		// surface per index since v0.8, and rebuilding is also how a mirror that
		// was deleted stops being drawn - a list assembled from what is in the
		// world cannot outlive what is in the world.
		std::vector<engine::render::SurfaceView> Surfaces;

		// Cube faces of this world's cross-world wormhole mouths, imported from
		// the far worlds by `UpdatePortalImages`.
		std::vector<engine::render::WormholeImportedFace> WormholeFaces;

		// Whether the drawn world holds a wormhole mouth that leads to another
		// world, so its far cube faces are requested.
		//
		// Set while the world is open, because that is the only place the
		// question can be asked cheaply, and read after every `Enter` has closed
		// - `Universe::Enter` is not re-entrant and attaching enters the far
		// world.
		bool Windowed = false;

		// This frame's particle batches, one per emitter with something alive.
		//
		// **A member rather than a local, for `Surfaces`' reason**: the vector's
		// capacity survives from frame to frame, so a steady scene stops
		// allocating after the first one. At a hundred thousand emitters that is
		// the difference between one allocation and one a frame.
		//
		// **Only the rendered world fills it.** A batch points at a block of that
		// world's pool and a birth names a slot of it, and a second world's pool
		// is a different allocation - so mixing two worlds in one frame would
		// hand the renderer indices into a buffer they do not belong to.
		engine::render::ParticleFrame Particles;

		// This frame's beams and trails, as spans into the drawn world's buffer.
		//
		// **Spans and not vectors, unlike `Particles`.** A particle batch has to
		// be assembled - the shared half comes off the emitter and the particles
		// come out of the pool - so there is a list to own. A ribbon buffer is
		// already exactly what the renderer takes, so copying it would be moving
		// the vertices twice to gain nothing.
		//
		// Valid for the frame and only for the frame: collecting the next one
		// clears and refills the buffer, after `Render`.
		std::span<const engine::effects::RibbonVertex> RibbonVertices;
		std::span<const engine::effects::RibbonRun> RibbonRuns;
		const engine::effects::FaceImageStretch *RibbonFaces = nullptr;

		// The drawn world's highlights, collected beside its deformers each
		// frame and kept so the lists keep their capacity.
		engine::gui::HighlightFrame Highlights;

		// The drawn world's projected decals, kept for the same reason.
		engine::effects::DecalFrame Decals;

		// The point and spot lights nearest this frame's eye.
		//
		// A vector rather than a span, unlike the ribbons: the set is *chosen*
		// from the world rather than taken whole, so there is a list to own. Its
		// capacity survives the frame for `Surfaces`' reason.
		std::vector<engine::render::SceneLight> Lights;

		engine::core::CFrame ComposedFrame;
		// arch-waiver ecs-copy: composed from N views for one frame out. No world
		// holds this camera, because it is not any world's camera.
		engine::scene::Camera ComposedCamera;

		// N views in, one frame out. The renderer draws what this composed
		// rather than reaching into a store that somebody else is writing.
		Compositor Views;

		std::vector<engine::render::SystemTiming> SystemTimings;

		// The frame graph's other rows over the last ten drawn frames, and the
		// heap over its last ten samples. Filled while F5 is open.
		engine::core::FrameRowWindow SystemWindow;
		engine::core::FrameRowWindow CounterWindow;
		engine::core::HeapWindow HeapSamples;
		// Which figure of them F5 shows, on Q and E.
		engine::core::FrameStatistic ProfilerStatistic = engine::core::FrameStatistic::Raw;

		// The heap tree and growth report, refreshed when a reading is taken
		// rather than when the panel repaints.
		//
		// **Because fitting a slope is a pass over the whole retained window.**
		// The panel repaints twenty times a second and a reading is taken once,
		// so doing this on the drawing path would run the fit four hundred times
		// for every sample it had to fit - and the heap panel would then be the
		// most expensive thing in the frame it is reporting on.
		std::vector<engine::core::HeapTreeRow> HeapRows;
		std::vector<engine::core::HeapGrowth> HeapGrowth;
		std::vector<engine::core::HeapSample> HeapHistory;
		engine::core::HeapTotals HeapTotals;
		std::vector<uint64_t> GpuHeapHistory;
		engine::render::GpuMemoryStatistics GpuHeapTotals;

		bool Running = false;
		int64_t FramesDrawn = 0;

		// A one-second window over the rendered world's ticks, so the panel can
		// show the rate the simulation achieved rather than the one it was asked for.
		engine::core::RateMeter SimulationRate;
		// Whether `update_counts` was called, and whether and when the updates report began.
		bool UpdatesAsked = false;
		bool UpdatesReporting = false;
		double UpdatesFrom = 0.0;
		int ProfilerScroll = 0;
		// How deep the flamegraph is drawn, on - and =. Starts at everything
		// that was recorded; a deep tree is unreadable and a shallow one hides
		// the answer, so which it is has to be adjustable while looking at it.
		uint32_t ProfilerDepth = engine::core::FrameGraph::MAXIMUM_DEPTH;

		// When the panels were last drawn, and what they were showing at the
		// time.
		//
		// The overlay texture holds the last image drawn into it and is
		// presented from there every frame, so the panels are regenerated on a
		// clock rather than per frame - a person cannot read a number that
		// changes a thousand times a second, and rasterising one costs the same
		// whether they can or not.
		//
		// The rest is what forces an early redraw. A tab change or a scroll that
		// waited for the next tick would read as a dropped key press.
		double PanelsDrawn = 0.0;
		bool PanelsShown = false;
		engine::render::ProfilerTab PanelTab = engine::render::ProfilerTab::Frame;
		int PanelScroll = 0;
		uint32_t PanelDepth = engine::core::FrameGraph::MAXIMUM_DEPTH;
		engine::core::FrameStatistic PanelStatistic = engine::core::FrameStatistic::Raw;
		int PanelWidth = 0;
		int PanelHeight = 0;

		engine::render::FrameResult LastFrame;
	};
}
