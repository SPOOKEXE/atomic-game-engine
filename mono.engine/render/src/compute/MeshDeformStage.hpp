#pragma once

// The post-skin deformation stage: runs once a frame, after bones resolve and
// before any pass draws, for every drawn part that has a deformer.
//
// For each such part one command buffer skins the mesh into a world-space
// `Deformed` buffer (position, normal, tangent), runs its deformers in `Order`
// (Tension, SkinContact, MeshDeformer programs, then WrinkleMesh, which
// changes the drawn mesh), rebuilds normals and tangents by gathering over
// one-ring lists built once per topology, and stores the drawn vertices in the
// instance's mesh space in the frame's deformed draw buffer. The vertex stages
// read them in place of skinning (`deformed-mesh.glsl`), so depth, G-buffer,
// shadows and every authored `Vertex()` hook see the same shape. A part with no
// deformer is never looked at, and a draw with no record skins as before.
//
// A ClothLattice the device solves (`ClothStage`) takes its vertices from there
// in place of skinning.
//
// Nothing here decides anything in a world; the stage is cosmetic and client-only, and `scene::meshdeform` is
// the CPU twin of its arithmetic for hosts that have no GPU.
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>

#include <cstdint>
#include <memory>
#include <span>

struct SDL_GPUBuffer;

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	class Renderer;
	struct MeshEntry;
	struct View;

	// What one frame of the stage did, for profiling and tests.
	struct MeshDeformStatistics {
		// Parts deformed and vertices stored for drawing.
		uint32_t Parts = 0;
		uint32_t Vertices = 0;
		// Compute dispatches recorded.
		uint32_t Dispatches = 0;
		// Device milliseconds of the latest timed stage, from timestamps.
		double DeviceMilliseconds = -1.0;
		// Particles of the cloth the device solves, and the device
		// milliseconds of its latest timed solve.
		uint32_t ClothParticles = 0;
		double ClothDeviceMilliseconds = -1.0;
		// Copies gathered before this frame that still wait for a frame with a part to draw.
		uint32_t WaitingUploads = 0;
	};

	class MeshDeformStage {
	  public:
		// The renderer's private state, which the stage borrows for the device,
		// the mesh table and pipeline loading.
		explicit MeshDeformStage(void *rendererState);
		~MeshDeformStage();
		MeshDeformStage(const MeshDeformStage &) = delete;
		MeshDeformStage &operator=(const MeshDeformStage &) = delete;

		// Deforms every part the views name, once per world and part.
		void Run(std::span<const View> views);

		// The skin word for a drawn row of `world`, or ~0 when the stage holds no
		// deformed vertices for that part drawing `mesh`.
		uint32_t SkinWord(core::Name world, uint64_t source, const MeshEntry &mesh) const;

		// Whether any part holds deformed vertices, so `SkinWord` can answer other than ~0.
		bool HasDeformed() const;

		// The frame's deformed draw buffer, or null before any part was deformed.
		SDL_GPUBuffer *DrawBuffer() const;
		// How much of it the frame's parts fill.
		uint32_t DrawBytes() const;

		// Writes completed readbacks of `world` into its parts' `DeformReadback`
		// and SkinContacts' `SkinContactState`.
		void Publish(ecs::Store &store, core::Name world);

		const MeshDeformStatistics &Statistics() const;

		// Releases every device resource. Called before the device goes.
		void Shutdown();

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};
}
