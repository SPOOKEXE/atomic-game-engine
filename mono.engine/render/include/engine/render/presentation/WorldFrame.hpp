#pragma once

// Which frame a world is drawn with, the frame its `RaytraceOptions` ask for, and what the
// player at this machine made of either.
//
// Client and Studio both ask here, so a world looks the same in either.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace engine::render {
	class Renderer;

	// What a host asks for a world. Equal answers need no second install.
	//
	// @since v0.28
	struct WorldFrame {
		// The frame by name, and what is drawn when a device refuses the rays.
		core::Name Profile;
		// The options that take its place, or nothing.
		std::optional<scene::RaytraceOptions> Raytrace;
		// How either is upscaled, or nothing for the way its author made it.
		std::optional<scene::UpscaleOptions> Upscale;
		// What the player wants of rays, over the two above. `DrawnWorldFrame` settles it.
		scene::RayTracingChoice RayTracing = scene::RayTracingChoice::Game;
		// `Lighting.RenderingFallback`.
		core::Name Fallback{};

		bool operator==(const WorldFrame &) const = default;
	};

	// What the game asks for is the first of: the `Lighting.RenderingProfile` this machine's scripts
	// picked, the ray tracing settings of `Lighting` when they are on, `Lighting.RenderingProfile`, and
	// `setting`. The player's `scene::PlayerGraphics` goes over it. A host whose command line names a
	// frame does not ask.
	//
	// The upscaling is the first of `player` and `Lighting`'s that names an upscaler.
	//
	// @param store   The world.
	// @param setting The world's own setting.
	// @param player  What the settings of this machine say.
	WorldFrame
	WorldFrameOf(const ecs::Store &store, core::Name setting, const scene::UpscaleOptions &player = {});

	// Whether a frame sends rays into the world: a node of its own does, one inside a subgraph, or
	// one of the frame it names for cameras or doorways. A frame that cannot be built counts as
	// one that does, since nobody can say.
	//
	// @param document The frame.
	// @param library  The set it belongs to. May be null.
	// @since v0.29
	bool TracesRays(const graph::PipelineDocument &document, const graph::PipelineSet *library = nullptr);

	// Why this device cannot trace rays, or empty when it can.
	//
	// @since v0.29
	std::string WhyNoRays(const Renderer &renderer);

	// One way a player may have rays, and why not.
	//
	// @since v0.29
	struct RayTracingAnswer {
		scene::RayTracingChoice Choice = scene::RayTracingChoice::Game;
		// A sentence for the player, empty when the choice can be had.
		std::string Refusal;

		bool operator==(const RayTracingAnswer &) const = default;
	};

	// Every choice in the order a menu lists them. `Game` and `Off` can always be had. The ones that
	// trace need a device that does, and a game drawn with one of the engine's own 3D frames, for
	// they would put the engine's picture in place of the author's. Cheap enough for every frame of
	// an open menu.
	//
	// @param frame What `WorldFrameOf` said.
	// @since v0.29
	std::vector<RayTracingAnswer> RayTracingChoicesOf(
		const Renderer &renderer, const graph::PipelineSet &profiles, const WorldFrame &frame
	);

	// The frame that is installed for what was asked, with the player's choice settled: `RayTracing`
	// is `Game` and `Fallback` empty. A refused choice leaves the game's own frame.
	//
	// With rays off or refused by the device it is the first that fits:
	//
	// 1. The game's own frame, if it traces no rays.
	// 2. The one named in `Fallback`, if that traces none. One that does is passed over.
	// 3. A frame of the game's own that stood behind its `RaytraceOptions` and traces none.
	// 4. `RasterUpscaled`. Where that cannot run, `InstallWorldPipeline` takes `DefaultPBR`.
	//
	// @param noRays What `WhyNoRays` said.
	// @param passed Set to why the fallback was passed over, for the author, or left alone.
	// @since v0.29
	WorldFrame DrawnWorldFrame(
		const graph::PipelineSet &profiles,
		const WorldFrame &asked,
		const std::string &noRays,
		std::string *passed = nullptr
	);

	// The frame that is really drawn, out of the key `InstallWorldFrame` gave back. The game's
	// `RaytraceOptions` go by that name.
	//
	// @since v0.29
	core::Name FrameOfWorldKey(core::Name key);

	// The engine's traced frame of that mode, set as the options say. A camera whose picture
	// hangs in the world keeps the lighter frame the engine's own give it.
	graph::PipelineDocument RaytraceDocument(const scene::RaytraceOptions &options);

	// The document a renderer draws a frame with once it is upscaled as asked: `UpscaledDocument`
	// at what `UpscaleHere` gives, or the document itself when that cannot be made or is refused.
	//
	// @param profiles The set the document belongs to.
	// @param document The frame.
	// @param upscale  What was asked for, which this renderer may answer with the next best.
	// @param why      Set to the reason when the document comes back as it was.
	graph::PipelineDocument DocumentUpscaledHere(
		const graph::PipelineSet &profiles,
		Renderer &renderer,
		const graph::PipelineDocument &document,
		const scene::UpscaleOptions &upscale,
		std::string &why
	);

	// `InstallWorldPipeline` for a `WorldFrame`. The options' frame goes in as `RaytraceOptions`,
	// and one the renderer refuses leaves the world with its named one. `Upscale` changes the
	// document of whichever is drawn and not its key, and one that cannot be upscaled is drawn as
	// it is, with the reason in the log. A traced frame that the renderer refuses gives way as
	// `DrawnWorldFrame` says.
	//
	// @param profiles The universe-authored pipeline documents.
	// @param renderer The runtime pipeline cache.
	// @param world    The stable world number used to qualify the installed key.
	// @param asked    What `WorldFrameOf` said.
	// @return The installed key, or an invalid name when every candidate failed.
	core::Name InstallWorldFrame(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, const WorldFrame &asked
	);
}
