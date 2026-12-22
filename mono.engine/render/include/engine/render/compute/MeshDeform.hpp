#pragma once

// What a host does with the post-skin deformation stage between frames.
//
// The stage itself runs inside `Renderer::Render`, before any pass draws, for
// every part the views' `MeshDeformers` rows name. What it reads back (a
// part's deformed positions when a script asked for them, and each
// SkinContact's contacts) arrives a few frames later; a host publishes it into
// the world it came from with this call, once a frame, on the world's thread.
//
// @tier L12 · client

#include <engine/core/Name.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;

	// Offers the world's cloth a device to solve it (see
	// `scene/deform/DeviceCloth.hpp`) and writes the completed readbacks of the world named `world` into its
	// parts' `scene::DeformReadback` and SkinContacts' `scene::SkinContactState`.
	void PublishMeshDeformReadbacks(Renderer &renderer, ecs::Store &store, core::Name world);

	// Parts deformed, vertices stored and dispatches recorded by the last frame's
	// stage, and the device milliseconds of the most recent stage whose
	// timestamps resolved (negative before any), measured while the renderer
	// profiles at its full tier or with `ENGINE_DEFORM_TIMING` set.
	struct MeshDeformFrame {
		uint32_t Parts = 0;
		uint32_t Vertices = 0;
		uint32_t Dispatches = 0;
		double DeviceMilliseconds = -1.0;
		// Particles of the cloth the device solves, and the device milliseconds
		// of its most recent solve timed as the stage is.
		uint32_t ClothParticles = 0;
		double ClothDeviceMilliseconds = -1.0;
	};
	MeshDeformFrame LastMeshDeformFrame(const Renderer &renderer);
}
