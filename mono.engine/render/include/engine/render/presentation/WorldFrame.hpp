#pragma once

// Which frame a world is drawn with, and the frame its `RaytraceOptions` ask for.
//
// Client and Studio both ask here, so a world looks the same in either.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>

#include <cstdint>
#include <optional>
#include <string>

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

		bool operator==(const WorldFrame &) const = default;
	};

	// The first of: the `Lighting.RenderingProfile` this machine picked for itself, the ray tracing
	// settings of `Lighting` when they are on, `Lighting.RenderingProfile`, and `setting`. A host whose
	// command line names a frame does not ask.
	//
	// The upscaling is the first of `player` and `Lighting`'s that names an upscaler.
	//
	// @param store   The world.
	// @param setting The world's own setting.
	// @param player  What the settings of this machine say.
	WorldFrame
	WorldFrameOf(const ecs::Store &store, core::Name setting, const scene::UpscaleOptions &player = {});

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
	// it is, with the reason in the log.
	//
	// @param profiles The universe-authored pipeline documents.
	// @param renderer The runtime pipeline cache.
	// @param world    The stable world number used to qualify the installed key.
	// @param frame    What `WorldFrameOf` said.
	// @return The installed key, or an invalid name when every candidate failed.
	core::Name InstallWorldFrame(
		const graph::PipelineSet &profiles, Renderer &renderer, uint64_t world, const WorldFrame &frame
	);
}
