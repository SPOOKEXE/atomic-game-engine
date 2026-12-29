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

#include <cstdint>
#include <optional>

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

		bool operator==(const WorldFrame &) const = default;
	};

	// The first of: the `Lighting.RenderingProfile` this machine picked for itself, the ray tracing
	// settings of `Lighting` when they are on, `Lighting.RenderingProfile`, and `setting`. A host whose
	// command line names a frame does not ask.
	//
	// @param store   The world.
	// @param setting The world's own setting.
	WorldFrame WorldFrameOf(const ecs::Store &store, core::Name setting);

	// The engine's traced frame of that mode, set as the options say. A camera whose picture
	// hangs in the world keeps the lighter frame the engine's own give it.
	graph::PipelineDocument RaytraceDocument(const scene::RaytraceOptions &options);

	// `InstallWorldPipeline` for a `WorldFrame`. The options' frame goes in as `RaytraceOptions`,
	// and one the renderer refuses leaves the world with its named one.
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
