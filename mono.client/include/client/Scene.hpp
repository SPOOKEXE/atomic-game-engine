#pragma once

// Client presentation and world setup.
//
// Components belong to the engine modules that define them. This header adds
// client orchestration, presentation state and world setup without owning a
// second copy of simulation state. Per-entity data remains in components and
// world-scoped data remains in store resources.

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/View.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/render/portal/PortalImageHost.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/world/Universe.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
	class Renderer;
}

namespace engine::script {
	struct NodeGraphHost;
	struct RuntimeLimits;
}

namespace client {
	// --- resources: one of each, for the whole world -----------------------

	using engine::render::CollectSurfaceViews;

	// One world, as the things that address worlds by name see it.
	//
	// @since v0.17
	struct WorldIdentity {
		// The world itself.
		engine::world::WorldId Id;

		// The name a scene authored against this world. Its own for a world the
		// host owns, and the world it mirrors for a replica - see
		// `world::Replica::Of`.
		engine::core::Name Authored;

		// Whose copy this is, from `world::Replica::View`. Invalid for a world
		// that is not a replica.
		engine::core::Name View;

		// Whether this world is somebody's copy rather than the original.
		bool IsReplica = false;
		// A replica becomes a presentation destination after one complete tick.
		bool Ready = true;
		// Hosted in another process and reached only through presentation.
		bool IsRemote = false;
	};

	// Every world in the universe, with the name its panes are addressed by.
	//
	// **Because `Universe::NameOf` is not that name once a host mirrors a
	// world.** A replica is registered apart from what it mirrors - rule 4 makes
	// a name the identity, so two worlds cannot share one - and the editor's are
	// `"<world> (client 1)"`. Everything a scene *authored* still says
	// `"<world>"`: a `Portal.DestinationWorld` is a string somebody typed and
	// replication carries it across verbatim. Comparing those two directly is
	// what made a cross-world pane in a client's view show a flat slab, because
	// nothing on either side of the pair recognised the other.
	//
	// **Enters every world, so it must be called from outside one.**
	// `Universe::Enter` is not re-entrant and the resource this reads lives in
	// each store.
	//
	// @param universe The worlds.
	// @param worlds   Cleared and filled, keeping capacity.
	// @return How many worlds were written.
	// @since v0.17
	size_t SurveyWorlds(engine::world::Universe &universe, std::vector<WorldIdentity> &worlds);

	// Which world a pane in `viewer` means when it names `wanted`.
	//
	// **The same viewer's copy, or the original.** A host that mirrors a
	// universe for two clients holds two copies of every world, and a hole in
	// one client's copy of a room leads to that client's copy of the next -
	// pointing it at the other client's would show one player another player's
	// interpolated view, and pointing it at the authority would show a room
	// nobody's character is in. So a replica prefers a replica of the same
	// `View`, after its first complete tick. Joining replicas are excluded;
	// until then the live authority remains the presentation source. Among
	// equal views a world in this process beats a remote endpoint, because it
	// draws any camera at once where the endpoint answers a round trip later.
	//
	// Pure, and deliberately: `SurveyWorlds` does the entering once and this
	// decides, so a pass resolving several names pays for one walk.
	//
	// @param worlds The survey.
	// @param viewer The world being drawn.
	// @param wanted The name the pane carries.
	// @return The world to draw, or an invalid id where the name matches
	//         nothing but the viewer itself.
	// @since v0.17
	engine::world::WorldId ResolveDestinationWorld(
		std::span<const WorldIdentity> worlds, engine::world::WorldId viewer, const engine::core::Name &wanted
	);

	// Which far worlds a viewport's wormhole faces are captured from. An
	// explicitly admitted, snapshot-ready replica may replace its remote
	// producer. Merely discovering or staging a replica does not select it.
	struct PortalImageWorldSelection {
		// Destination admitted for presentation after its snapshot is ready.
		engine::world::WorldId AdmittedDestination;
		// Destination actually selected for this viewport.
		engine::world::WorldId PresentedDestination;
	};
	// Requests the cube faces of the drawn world's cross-world wormhole mouths
	// from their far worlds and fills `wormholeFaces` with the retained images.
	// A viewport with no faces to fill, or no cross-world mouth, is removed
	// from the image host.
	void UpdatePortalImages(
		engine::world::Universe &universe,
		engine::render::PortalImageHost &images,
		engine::world::WorldId world,
		const engine::render::View &viewer,
		const engine::render::PortalImageDemandSettings &settings,
		float alpha,
		engine::render::PortalImageHost::Time now,
		PortalImageWorldSelection worlds = {},
		// Filled with the cube faces of this world's cross-world wormhole
		// mouths, requested from the far worlds in the same submission.
		std::vector<engine::render::WormholeImportedFace> *wormholeFaces = nullptr
	);

	// Answers every local world's far-world camera casts (`physics::
	// AskWormholeArm`) in the worlds they name, resolved as a wormhole face
	// is (`ResolveDestinationWorld`). A cast whose far world is not in this
	// process gets no answer. Between frames, outside every tick and present.
	//
	// @return How many casts were answered.
	size_t ServeWormholeFarCasts(engine::world::Universe &universe);

	// Builds the scene by running a Luau file instead of a C++ loop.
	//
	// The entities, the components and the systems that move them all come from
	// `engine::examples::LoadScene`, which every program shares. What this adds
	// is the client's half and only that: a camera to look through and a draw
	// list to fill. A server calls the same loader and adds neither.
	//
	// **The runtime comes back**, because the client has to be able to reach the
	// VM of the world it is drawing: `Runtime::DeliverGuiEvents` is how a
	// `TextButton`'s `Activated` gets from `gui::Router` to a script, and until
	// v0.15 this loader kept the only reference. A shipped client running a
	// `--script` scene therefore routed its interface input, produced the
	// events, and had nowhere to deliver them - every button in every scripted
	// scene was silent in the one program a game ships.
	//
	// @param store     The world to build into.
	// @param scheduler The systems to install.
	// @param path      The `.luau` file to run.
	// @param reserve   How much draw-list capacity to reserve up front.
	// @param runtime   Set to the VM that ran the scene, when not null.
	// @param limits    Optional host-owned limits for the scene's runtime.
	// @return `false` when the script could not be read, compiled or run.
	bool BuildScriptedWorld(
		engine::ecs::Store &store,
		engine::ecs::Scheduler &scheduler,
		const std::string &path,
		uint32_t reserve,
		std::shared_ptr<engine::script::Runtime> *runtime = nullptr,
		const engine::script::RuntimeLimits *limits = nullptr
	);

	// Establishes the player a single-player client looks through.
	//
	// This happens before scripts start, so `Players.LocalPlayer` is already a
	// real instance at a top-level script statement. The `StarterGui` template
	// is reset separately after startup, because the script may be what authors
	// that template.
	//
	// Idempotent. A world that already names a live local player keeps it.
	//
	// @param store The client-owned world.
	// @return The local player, or a null entity if the world refuses one.
	// @since v0.19
	engine::ecs::Entity EnsureLocalPlayer(engine::ecs::Store &store);

	// Turns on the change tracking that `InstallPresentation` needs.
	//
	// That does it too, so this is only for whoever fills a large world first.
	// Tracking turned on in a full world moves every instance once more: 2.3
	// seconds of a debug build for 600,000 of them, against nothing while the
	// world is empty.
	//
	// @param store The world, before its content.
	// @since v0.28
	void ObservePresentation(engine::ecs::Store &store);

	// Does what the first presented frame of a world does once: which instances
	// are in the world, which of them are drawn, and what content they name.
	//
	// That frame does it anyway, so this is only for whoever fills a large world
	// on another thread. For 600,000 instances the frame would hold the window
	// for three and a half seconds of a debug build. Call it on the thread that
	// owns the store, with the content complete.
	//
	// @param store The world, with its content.
	// @param progress Given how much is done, from 0 to 1, between the steps. It
	//        answers false to leave the rest to the first frame. May be empty.
	// @return False when `progress` ended it early.
	// @since v0.28
	bool SettlePresentation(engine::ecs::Store &store, const std::function<bool(float)> &progress = {});

	// The client's half of a world, installed onto one somebody else built.
	//
	// **`BuildScriptedWorld` is the demo's entry point and this is the general
	// one.** A studio opens a world out of a game file rather than out of a
	// `.luau`, and a world with no draw list is a world that renders as an
	// empty frame - which reads as a broken renderer rather than as a missing
	// system, and cost an afternoon to find once.
	//
	// Installs a `DrawList`, the previous-transform capture that rendering
	// interpolates from, and the collector that fills the list. Does **not**
	// install `move-camera`: a world being edited is looked at through the
	// editor's camera, and a second thing writing the same `Transform` is the
	// bug `BuildScriptedWorld`'s comment describes.
	//
	// @param store     The world.
	// @param scheduler The systems to install into.
	// @param reserve   How much draw-list capacity to reserve up front.
	void
	InstallPresentation(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler, uint32_t reserve = 0);

	// Gives a world an orbiting camera, when it has none of its own.
	//
	// **A scene that placed its own camera keeps it**, which is the rule
	// `BuildScriptedWorld` already holds and the reason it is a rule: running
	// the placeholder orbit beside a script that aimed a camera is two things
	// writing one `Transform`, the second winning silently every tick. That is
	// not hypothetical - it made `Mirrors-1-world.luau` compute its reflection
	// for a position the viewer was no longer at, and the mirror looked broken.
	//
	// A game file's world usually has no camera, because a camera is something
	// a script makes and the studio does not author one. So single-player needs
	// this and the editor does not: the editor looks through its own camera,
	// which is not an entity in any world.
	//
	// @param store     The world.
	// @param scheduler The systems to install into.
	// @return `true` when a camera was installed, `false` when the world
	//         already had one.
	bool InstallDefaultCamera(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler);

	// Restores the fallback camera system after a serialized world is loaded.
	// A saved fallback camera already has an active camera resource, so it is
	// intentionally separate from InstallDefaultCamera.
	bool RestoreDefaultCameraMovement(engine::ecs::Store &store, engine::ecs::Scheduler &scheduler);

	// Installs one universe rendering profile under a key qualified by world.
	//
	// The renderer owns compiled device plans and knows nothing about stores.
	// This client-tier join reads the universe `PipelineSet`, removes a stale key
	// from an earlier install, and hands one complete graph across. Two worlds may
	// select the same profile without colliding because the installed key
	// includes `world`.
	//
	// The world's selected profile is tried first. Otherwise `DefaultPBR` and
	// then each remaining profile are tried, which also recovers from an invalid
	// authored graph. Profiles that this world does not select stay as documents
	// and consume no runtime renderer resources.
	// An invalid return selects the renderer's standard frame.
	//
	// The render pipelines of a set, as graphs `NodeGraph` can open read-only.
	// Borrows the set, which outlives every runtime given the host.
	std::shared_ptr<const engine::script::NodeGraphHost>
	PipelineGraphHost(const engine::graph::PipelineSet &profiles);

	// @param profiles The universe's authored documents.
	// @param renderer The runtime cache to update.
	// @param world    The stable world number used to qualify keys.
	// @param selected The profile selected in this world's settings.
	// @return The key this world's primary view should select.
	engine::core::Name InstallRenderingProfiles(
		const engine::graph::PipelineSet &profiles,
		engine::render::Renderer &renderer,
		uint64_t world,
		engine::core::Name selected
	);

	// The frames `--rendering-profile` can name, separated by commas: the engine's, then
	// those of `profiles` that the engine has none of.
	std::string FrameChoices(const engine::graph::PipelineSet &profiles = {});

	// The stable universe key assigned to a document named by --render-pipeline.
	inline constexpr const char *COMMAND_LINE_RENDER_PIPELINE = "Command Line Render Pipeline";

	// Reads, parses, and validates one demo render pipeline before a renderer
	// starts. On success it adds the document under COMMAND_LINE_RENDER_PIPELINE
	// and returns that selection. On failure it leaves `profiles` and `selected`
	// unchanged and explains the file, syntax, or graph error in `error`.
	//
	// The file holds one document, or a set: a frame with the subgraphs it uses.
	// A set's only frame is the one drawn, or the one named `main` when it has more.
	// Where there is no such file, `path` may name a frame of the engine, a member of
	// `world::RenderingProfile`.
	bool LoadRenderPipelineFile(
		const std::filesystem::path &path,
		engine::graph::PipelineSet &profiles,
		engine::core::Name &selected,
		std::string &error
	);

	// Registers this module's own types under explicit names.
	//
	// **`DrawList` had no registration at all until v0.7.** It is
	// a resource, a resource is keyed by a component id, and
	// `Store::SetResource` was minting one under the compiler's spelling of the
	// type - which is rule 4's exact failure and sat unnoticed because nothing
	// had ever snapshotted a world that had one. The studio's Stop does.
	//
	// The client-private fallback camera state is registered here for the same
	// reason. Idempotent, and called by both entry points above. Call it before
	// anything touches either resource: `Components::Of<T>` caches its answer
	// per type per process, so an explicit registration arriving second aborts
	// rather than leaving two names for one thing.
	void RegisterClientComponents();
}
